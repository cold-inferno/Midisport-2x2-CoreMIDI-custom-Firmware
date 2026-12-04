/* SPDX-License-Identifier: GPL-2.0-only
 * Host tests of the MIDI parser (midi.h) and the USB descriptors (usb_desc.h). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM
static unsigned char events[2000000][4];
static int count;
static void emit(unsigned char h, unsigned char a, unsigned char b, unsigned char c) {
  unsigned char *e = events[count++];
  e[0] = h; e[1] = a; e[2] = b; e[3] = c;
}
#include "midi.h"
#define CODE static const
#include "usb_desc.h"

/* MIDI bytes in a USB-MIDI event, by code index number */
static const int cin_len[16] = {0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};

static void reset(void) { count = 0; memset(ps_cmd, 0, 2); memset(ps_n, 0, 2); }

static void check(const char *name, int port, const u8 *in, int n, const u8 *want, int nwant) {
  reset();
  for (int i = 0; i < n; i++) ps_byte(port, in[i]);
  if (count * 4 != nwant || memcmp(events, want, nwant)) {
    printf("FAIL %s\n", name);
    for (int i = 0; i < count; i++)
      printf(" %02x %02x %02x %02x\n", events[i][0], events[i][1], events[i][2], events[i][3]);
    exit(1);
  }
  printf("ok %s\n", name);
}
#define B(...) (const u8[]){__VA_ARGS__}, sizeof((const u8[]){__VA_ARGS__})

/* Independent reference: splits into whole messages, returns them as a flat valid MIDI stream. */
static int reference(const u8 *in, int n, u8 *out) {
  int o = 0, status = 0, sysex = 0, have = 0, need = 0;
  u8 data[3];
  for (int i = 0; i < n; i++) {
    int b = in[i];
    if (b >= 0xF8) {
      if (b != 0xF9 && b != 0xFD) out[o++] = b;
    } else if (b >= 0x80) {
      if (sysex) { out[o++] = 0xF7; sysex = 0; }
      status = have = 0;
      if (b == 0xF0) { sysex = 1; out[o++] = b; }
      else if (b == 0xF6) out[o++] = b;
      else if (b <= 0xF3) {
        status = b;
        need = (b >= 0xC0 && b < 0xE0) || b == 0xF1 || b == 0xF3 ? 1 : 2;
      }
    } else if (sysex) {
      out[o++] = b;
    } else if (status) {
      data[have++] = b;
      if (have == need) {
        out[o++] = status;
        memcpy(out + o, data, have);
        o += have; have = 0;
        if (status >= 0xF0) status = 0;
      }
    }
  }
  return o;
}

static int pick(const u8 *in, int n, u8 *out, int realtime) {
  int k = 0;
  for (int i = 0; i < n; i++) if ((in[i] >= 0xF8) == realtime) out[k++] = in[i];
  return k;
}

static void fuzz(void) {
  enum { N = 3000 };
  static u8 in[2][N], got[6 * N], ref[6 * N], got2[6 * N], ref2[6 * N];
  for (int seed = 1; seed <= 300; seed++) {
    srand(seed);
    reset();
    for (int i = 0; i < N; i++) for (int p = 0; p < 2; p++) {
      int r = rand(), before = count;
      in[p][i] = r % 4 == 0 ? 0x80 | (r >> 8 & 127) : r % 9 == 1 ? (r >> 8 & 1 ? 0xF0 : 0xF7) : r >> 8 & 127;
      ps_byte(p, in[p][i]);
      assert(count - before <= 2);
    }
    for (int p = 0; p < 2; p++) {
      int g = 0, r = reference(in[p], N, ref);
      for (int i = 0; i < count; i++) if (events[i][0] >> 4 == p) {
        int len = cin_len[events[i][0] & 15];
        assert(len);
        for (int k = 0; k < 3; k++) if (k < len) got[g++] = events[i][1 + k]; else assert(!events[i][1 + k]);
      }
      /* realtime may overtake an unfinished message, so the two streams are compared separately */
      for (int rt = 0; rt < 2; rt++) {
        int a = pick(got, g, got2, rt), c = pick(ref, r, ref2, rt);
        int held = !rt && ps_cmd[p] == 0xF0 ? ps_n[p] : 0;      /* end of an open sysex, not sent yet */
        if (a + held != c || memcmp(got2, ref2, a)) {
          printf("FAIL fuzz seed %d port %d realtime %d: %d %d\n", seed, p, rt, a, c);
          exit(1);
        }
      }
    }
  }
  puts("ok random data on two interleaved ports");
}

static void descriptors(void) {
  const u8 *d = cfg_desc;
  int size = sizeof cfg_desc, p = 0, midi = -1, ids = 0;
  int jack[16] = {0}, source[16] = {0};               /* jack: direction (2 in, 3 out) * 10 + type */
  assert(size == (d[2] | d[3] << 8) && d[7] & 0x80);
  while (p < size) {
    const u8 *x = d + p;
    assert(x[0] > 1);
    if (x[1] == 0x24 && x[2] == 1 && x[0] == 7) {     /* MIDI streaming header */
      midi = p;
      assert((x[5] | x[6] << 8) == size - p);
    } else if (midi >= 0 && x[1] == 0x24) {           /* jack */
      int id = x[4];
      assert(!jack[id]);
      jack[id] = x[2] * 10 + x[3];
      ids++;
      if (x[2] == 3) source[id] = x[6];
    } else if (midi >= 0 && x[1] == 0x25) {           /* endpoints list embedded jacks only */
      for (int k = 0; k < x[3]; k++) assert(jack[x[4 + k]] % 10 == 1);
    }
    p += x[0];
  }
  assert(p == size && ids == 8);
  for (int i = 1; i <= 8; i++) if (jack[i] / 10 == 3)
    assert(jack[source[i]] / 10 == 2 && jack[source[i]] % 10 != jack[i] % 10);
  assert(source[3] == 2 && source[4] == 1 && source[7] == 6 && source[8] == 5);
  const u8 *str[] = {str0, str1, str2, str3, str4, str5};
  int len[] = {sizeof str0, sizeof str1, sizeof str2, sizeof str3, sizeof str4, sizeof str5};
  for (int i = 0; i < 6; i++) assert(str[i][0] == len[i] && str[i][1] == 3);
  assert(sizeof dev_desc == 18);
  puts("ok descriptors");
}

int main(void) {
  check("note", 0, B(0x90,60,100), B(9,0x90,60,100));
  check("running status, port B", 1, B(0x90,60,100,60,0), B(0x19,0x90,60,100, 0x19,0x90,60,0));
  check("clock inside note", 0, B(0x90,0xF8,60,0xFE,100), B(0xF,0xF8,0,0, 0xF,0xFE,0,0, 9,0x90,60,100));
  check("empty sysex", 0, B(0xF0,0xF7), B(6,0xF0,0xF7,0));
  check("sysex, 1 byte", 0, B(0xF0,1,0xF7), B(7,0xF0,1,0xF7));
  check("sysex, 2 bytes", 0, B(0xF0,1,2,0xF7), B(4,0xF0,1,2, 5,0xF7,0,0));
  check("clock inside sysex", 0, B(0xF0,1,0xF8,2,3,0xF7), B(0xF,0xF8,0,0, 4,0xF0,1,2, 6,3,0xF7,0));
  check("stray data after sysex", 0, B(0xF0,1,0xF7,5,5,5,5,5,5), B(7,0xF0,1,0xF7));
  check("sysex cut by tune request", 0, B(0xF0,1,2,0xF6), B(4,0xF0,1,2, 5,0xF7,0,0, 5,0xF6,0,0));
  check("program change", 0, B(0xC3,7,8), B(0xC,0xC3,7,0, 0xC,0xC3,8,0));
  check("time code, song position, song select", 0, B(0xF1,1,0xF2,2,3,0xF3,4,9),
        B(2,0xF1,1,0, 3,0xF2,2,3, 2,0xF3,4,0));
  fuzz();
  descriptors();
  return 0;
}
