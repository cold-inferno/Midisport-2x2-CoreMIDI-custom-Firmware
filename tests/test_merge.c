/* SPDX-License-Identifier: GPL-2.0-only
 * Host tests of the standalone merger (merge.h). Time advances in steps of 320 us, one MIDI byte. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char u8;
#define STEP_MS .32
#define QMEM
#define MEM
static u8 out[4000000];
static int nout, busy;                       /* bytes sent; transmitter busy */
static unsigned long now;
#define TX_READY (!busy)
#define TX_PUT(b) (out[nout++] = (b), busy = 1)
#define MNOW ((u8)(now / 16))                /* 16 steps are about 5 ms */
#include "merge.h"

static void fresh(void) { mq_reset(); nout = busy = 0; now = 0; }
static void step(int calls) { now++; busy = 0; while (calls--) mq_out(); }
static void wait_ms(double ms) { for (int n = ms / STEP_MS; n > 0; n--) step(2); }

/* ---- random traffic, compared message by message ---- */

typedef struct { u8 d[700]; int n; } Msg;
enum { MAX_MSGS = 3000, MAX_BYTES = 400000 };
static u8 in[2][MAX_BYTES], first[2][MAX_BYTES + 1];   /* first: this byte starts a message */
static int nin[2], nsent[2], ngot;
static Msg sent[2][MAX_MSGS], got[2 * MAX_MSGS];

static int data_len(u8 s) {
  if (s < 0xF0) return (s & 0xE0) == 0xC0 ? 1 : 2;
  return s == 0xF2 ? 2 : s == 0xF1 || s == 0xF3 ? 1 : 0;
}

/* splits the output into messages; returns the number of broken ones */
static int parse(void) {
  int status = 0, k = 0, sysex = 0, broken = 0;
  Msg *m = got;
  ngot = 0;
  for (int j = 0; j < nout; j++) {
    u8 b = out[j];
    if (sysex) {
      if (b < 0x80) { assert(m->n < 690); m->d[m->n++] = b; continue; }
      sysex = 0;
      if (b == 0xF7) { m->d[m->n++] = b; m++; ngot++; continue; }
      broken++;
    }
    if (b >= 0x80) {
      broken += k > 0;
      k = 0;
      if (b == 0xF7) broken++;
      else if (b == 0xF0) { sysex = 1; m->n = 1; m->d[0] = b; status = 0; }
      else if (b == 0xF6) { m->n = 1; m->d[0] = b; m++; ngot++; status = 0; }
      else status = b;
      continue;
    }
    if (!status) { broken++; continue; }
    if (!k) { m->d[0] = status; m->n = 1; }
    m->d[m->n++] = b;
    if (++k == data_len(status)) { m++; ngot++; k = 0; if (status >= 0xF0) status = 0; }
  }
  return broken + (k || sysex);
}

/* messages of input i carry i in their first data byte, so the output can be told apart */
static void generate(int i, int msgs, int with_sysex, int running_status) {
  u8 last = 0;
  nin[i] = 0;
  nsent[i] = msgs;
  for (int q = 0; q < msgs; q++) {
    Msg *m = &sent[i][q];
    int r = rand() % 100, tag = i * 64 + (rand() & 63);
    if (with_sysex && r < 3) {
      m->n = 0;
      m->d[m->n++] = 0xF0; m->d[m->n++] = i;
      for (int len = rand() % 120; len > 0; len--) m->d[m->n++] = rand() & 127;
      m->d[m->n++] = 0xF7;
    } else if (r < 10) {
      m->d[0] = 0xC0 | (rand() & 3); m->d[1] = tag; m->n = 2;
    } else {
      m->d[0] = (r < 50 ? 0x90 : r < 70 ? 0x80 : r < 90 ? 0xB0 : 0xE0) | (rand() & 1);
      m->d[1] = tag; m->d[2] = rand() & 127; m->n = 3;
    }
    int k = running_status && m->d[0] < 0xF0 && m->d[0] == last, start = 1;
    for (; k < m->n; k++, start = 0) { first[i][nin[i]] = start; in[i][nin[i]++] = m->d[k]; }
    assert(nin[i] < MAX_BYTES);
    last = m->d[0] < 0xF0 ? m->d[0] : 0;
  }
}

/* rate 1.0 is a full MIDI line per input; a message is not paused halfway */
static void run(double rate) {
  int pos[2] = {0, 0};
  double credit[2] = {0, 0};
  fresh();
  for (int idle = 0; idle < 20000; idle++) {
    for (int i = 0; i < 2; i++) {
      credit[i] += rate;
      if (pos[i] < nin[i] && (credit[i] >= 1 || !first[i][pos[i]])) {
        credit[i] -= 1;
        mq_in(i, in[i][pos[i]++]);
        idle = 0;
      }
    }
    step(6);
  }
}

static int same(const Msg *a, const Msg *b) { return a->n == b->n && !memcmp(a->d, b->d, a->n); }
static int source(const Msg *m) { return m->d[0] == 0xF0 ? m->d[1] : m->d[1] >> 6; }
static int shortened(const Msg *g, const Msg *s) {       /* a sysex that was ended early */
  return s->d[0] == 0xF0 && g->d[0] == 0xF0 && g->n < s->n && !memcmp(s->d, g->d, g->n - 1);
}

static void below_capacity(void) {
  for (int seed = 1; seed <= 200; seed++) {
    srand(seed);
    for (int i = 0; i < 2; i++) generate(i, 800, seed & 1, seed & 2);
    run(seed & 2 ? .3 : .45);
    assert(!parse());
    int c[2] = {0, 0};
    for (int g = 0; g < ngot; g++) {
      int i = source(&got[g]);
      assert(c[i] < nsent[i] && same(&got[g], &sent[i][c[i]]));
      c[i]++;
    }
    assert(c[0] == nsent[0] && c[1] == nsent[1]);
  }
  puts("ok below capacity: nothing lost, order kept per input");
}

static void overload(void) {
  long dropped = 0, total = 0;
  for (int seed = 1; seed <= 100; seed++) {
    srand(seed);
    for (int i = 0; i < 2; i++) generate(i, MAX_MSGS, seed & 1, seed & 2);
    run(1.0);
    assert(!parse());
    int c[2] = {0, 0};
    for (int g = 0; g < ngot; g++, total++) {
      int i = source(&got[g]);
      for (;; dropped++) {
        assert(c[i] < nsent[i]);
        Msg *s = &sent[i][c[i]++];
        if (same(&got[g], s) || shortened(&got[g], s)) break;
      }
    }
  }
  printf("ok twice the capacity: %ld messages through, %ld dropped whole, none broken\n", total, dropped);
}

static void garbage(void) {
  for (int seed = 1; seed <= 300; seed++) {
    srand(seed);
    for (int i = 0; i < 2; i++) {
      nin[i] = 4000;
      memset(first[i], 1, nin[i] + 1);
      for (int k = 0; k < nin[i]; k++) {
        int r = rand();
        in[i][k] = r % 4 == 0 ? 0x80 | (r >> 8) % 0x78 : r >> 8 & 127;
      }
    }
    run(.2 + .2 * (seed % 5));
    int sysex = 0;
    for (int j = 0; j < nout; j++) {
      assert(out[j] < 0xF8);
      if (out[j] == 0xF0) { assert(!sysex); sysex = 1; }
      else if (out[j] == 0xF7) { assert(sysex); sysex = 0; }
      else if (out[j] & 0x80) assert(!sysex);
    }
    assert(!sysex && owner == NOBODY);
  }
  puts("ok garbage: no realtime, every sysex closed");
}

/* ---- single situations ---- */

static int failures;
static void want(const char *name, const u8 *w, int n) {
  if (nout == n && !memcmp(out, w, n)) { printf("ok %s\n", name); return; }
  printf("FAIL %s:", name);
  for (int i = 0; i < nout; i++) printf(" %02x", out[i]);
  puts("");
  failures++;
}
static void feed(int i, const u8 *b, int n) { while (n--) { mq_in(i, *b++); wait_ms(STEP_MS + .01); } }
#define BYTES(...) (const u8[]){__VA_ARGS__}, sizeof((const u8[]){__VA_ARGS__})
#define FEED(i, ...) feed(i, BYTES(__VA_ARGS__))
#define WANT(name, ...) want(name, BYTES(__VA_ARGS__))
#define CHECK(name, ok) do { int ok_ = (ok); printf("%s %s\n", ok_ ? "ok" : "FAIL", name); failures += !ok_; } while (0)

/* time until n bytes are out, with a note on input 1 arriving after 32 ms */
static double stalled(int n) {
  for (int k = 0; k < 10000 && nout < n; k++) {
    if (k == 100) { mq_in(1, 0x91); mq_in(1, 61); mq_in(1, 99); }
    step(1);
  }
  return now * STEP_MS;
}

static void situations(void) {
  double ms;
  fresh(); mq_in(0, 0x90); mq_in(0, 60);
  ms = stalled(5);
  CHECK("half a note blocks the other input for 200 ms at most", out[2] == 0x91 && ms > 150 && ms < 260);
  fresh(); mq_in(0, 0xF0); mq_in(0, 1);
  ms = stalled(6);
  CHECK("unfinished sysex is closed after 1 s", out[2] == 0xF7 && out[3] == 0x91 && ms > 900 && ms < 1100);

  fresh(); FEED(1, 0xF2,1,2, 0xF1,3, 0xF3,4); wait_ms(20);
  CHECK("IN B: no song position, time code or song select", nout == 0);
  FEED(0, 0xF2,1,2, 0xF1,3, 0xF3,4); wait_ms(20);
  WANT("IN A: they pass", 0xF2,1,2, 0xF1,3, 0xF3,4);

  fresh(); FEED(0, 0x99,0x28,0x64); wait_ms(250); FEED(0, 0x28); wait_ms(250); FEED(0, 0x29,0x64,0x29,0); wait_ms(20);
  WANT("running status survives a stalled message", 0x99,0x28,0x64, 0x99,0x28, 0x99,0x29,0x64,0x29,0);
  fresh(); FEED(0, 0x99); wait_ms(250); FEED(0, 0x28,0x64); wait_ms(20);
  WANT("status, long pause, data", 0x99, 0x99,0x28,0x64);

  int ok = 1;
  for (int d = 200; d < 4000; d += 7) {
    fresh(); FEED(0, 0x99,0x3C,0x64); wait_ms(d); FEED(0, 0x99,0x3C,0); wait_ms(20);
    ok &= nout == 6 && out[3] == 0x99;
  }
  CHECK("status repeated after any pause", ok);
  fresh();
  for (int k = 0; k < 60; k++) { FEED(0, 0x99,0x3C,0x64); wait_ms(10); }
  int statuses = 0;
  for (int k = 0; k < nout; k++) statuses += out[k] == 0x99;
  CHECK("running status used, status repeated now and then", statuses >= 5 && statuses <= 20);

  const u8 ignored[] = {0xF7, 0xF4, 0xF5};
  for (int k = 0; k < 3; k++) {
    fresh(); FEED(0, 0x99,0x28,ignored[k]); FEED(1, 0x91,0x40,0x7F); wait_ms(20);
    WANT("message cut by an ignored status does not block", 0x99,0x28, 0x91,0x40,0x7F);
  }
  fresh(); FEED(1, 0x99,0x28, 0xF2,1,2); FEED(0, 0x91,0x40,0x7F); wait_ms(20);
  WANT("IN B cut by its own song position", 0x99,0x28, 0x91,0x40,0x7F);
  fresh(); FEED(0, 0xFE); FEED(0, 0xF8); FEED(0, 0xFF); FEED(1, 0x91,0x40,0x7F); wait_ms(20);
  WANT("realtime is not queued", 0x91,0x40,0x7F);
  fresh(); FEED(0, 0x99,0x28,0x64); mq_in(0, 0xF7); FEED(0, 0x28,0); wait_ms(20);
  WANT("F7 ends running status", 0x99,0x28,0x64);
  fresh(); FEED(0, 0x99,0x28, 0x99,0x29,0x64); wait_ms(20);
  WANT("cut by the same status: status sent again", 0x99,0x28, 0x99,0x29,0x64);

  const u8 tail[] = {0x80,60,0, 0x90,60,0}, more[] = {0x90,61,100, 0x80,60,0, 0x90,60,0};
  fresh();
  while (qfree(0) >= Q_LOW) { mq_in(0, 0x90); mq_in(0, 60); mq_in(0, 100); }
  for (unsigned k = 0; k < sizeof more; k++) mq_in(0, more[k]);
  wait_ms(400);
  CHECK("queue full: note-offs kept, note-ons dropped",
        nout >= 9 && !memcmp(out + nout - 6, tail, 6) && !memchr(out, 61, nout));
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  below_capacity();
  overload();
  garbage();
  situations();
  if (failures) printf("%d failures\n", failures);
  return failures > 0;
}
