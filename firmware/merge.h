/* SPDX-License-Identifier: GPL-2.0-only
 * Standalone MIDI merger core, shared by the firmware and the host tests.
 * Two inputs -> one merged stream, one whole message at a time, inputs taking turns.
 * A message starts going out before it is complete, so merging adds little delay.
 * The includer defines QMEM, MEM, u8, TX_READY, TX_PUT(b) and MNOW (a wrapping count of 5 ms ticks).
 * Realtime bytes (F8..FF) are handled elsewhere. Called from the main loop only: no locking.
 * The queues always hold explicit status bytes; a status inside a message means the previous
 * message was cut off. */
#define QSIZE 512u
#define QMASK (QSIZE - 1)
#define Q_SYX 32                 /* below this a sysex is ended early */
#define T_STATUS 20              /* x 5 ms: repeat the status byte at least this often */
#define T_NOTE   40              /* x 5 ms: give up on a message whose sender paused */
#define T_SYSEX 200              /* x 5 ms: same for sysex; must stay below 256 */
#define SYSEX 0xFF               /* value of 'left' while sending sysex */
#define NOBODY 2                 /* value of 'owner' between messages */
#define Q_LOW 64                 /* below this only note-offs get in, so notes do not hang */
#ifdef Q0AT
static __xdata __at(Q0AT) u8 q0[QSIZE];
#else
static QMEM u8 q0[QSIZE];
#endif
static QMEM u8 q1[QSIZE];
static MEM unsigned qw[2], qr[2];
static MEM u8 pst[2], pneed[2], pcnt[2], pb0[2], pflag[2];
#define P_SYX 1                  /* inside sysex */
#define P_OK  2                  /* current message is being queued as it arrives */
#define P_RUN 4                  /* next data byte starts a running-status message */
/* owner: input whose message is being sent; left: its remaining data bytes; outSt: running status
 * on the outputs; tOwn, tSt: when owner last sent, when a status was last sent */
static MEM u8 owner, lastIn, left, outSt, tOwn, tSt;

static unsigned qfree(u8 i) { return QSIZE - 1 - ((qw[i] - qr[i]) & QMASK); }
static void qput(u8 i, u8 b) { unsigned w = qw[i]; if (i) q1[w] = b; else q0[w] = b; qw[i] = (w + 1) & QMASK; }
static u8 qpeek(u8 i) { return i ? q1[qr[i]] : q0[qr[i]]; }
static void qdrop(u8 i) { qr[i] = (qr[i] + 1) & QMASK; }

static void mq_reset(void) {
  u8 i;
  for (i = 0; i < 2; i++) { qw[i] = qr[i] = 0; pst[i] = pcnt[i] = pflag[i] = 0; }
  owner = NOBODY; lastIn = 1; left = outSt = 0;
}

/* Queue one byte from input i. Messages that do not fit are dropped whole, except that note-offs
 * still get in when room is short. */
static void mq_in(u8 i, u8 b) {
  u8 f = pflag[i], s, cut;
  if (b >= 0xF8) return;                             /* realtime does not belong here */
  if (b & 0x80) {
    cut = (f & (P_OK | P_SYX)) == P_OK;              /* a half-queued message ends here */
    if (f & P_SYX) {
      if (f & P_OK) qput(i, 0xF7);
      pflag[i] = f = 0; pst[i] = 0;
      if (b == 0xF7) return;
    }
    pst[i] = 0; pcnt[i] = 0; pflag[i] = 0;
    f = qfree(i) >= Q_LOW ? P_OK : 0;
    s = (b == 0xF7 || b == 0xF4 || b == 0xF5 || (i && b >= 0xF1 && b <= 0xF3));  /* ignored; sync: IN A only */
    if (cut && (s || !f)) qput(i, 0xF7);             /* tell mq_out, or it waits for the rest */
    if (s) return;
    if (b == 0xF0) { if (f) qput(i, b); pflag[i] = f | P_SYX; return; }
    if (b == 0xF6) { if (f) qput(i, b); return; }
    pst[i] = b; pflag[i] = f;
    pneed[i] = (b < 0xF0) ? (((b & 0xE0) == 0xC0) ? 1 : 2) : (b == 0xF2 ? 2 : 1);
    if (f) qput(i, b);
    return;
  }
  if (f & P_SYX) {
    if (!(f & P_OK)) return;
    if (qfree(i) < Q_SYX) { qput(i, 0xF7); pflag[i] = P_SYX; }   /* end it cleanly, skip the rest */
    else qput(i, b);
    return;
  }
  s = pst[i];
  if (!s) return;
  if (f & P_RUN) {
    f = qfree(i) >= Q_LOW ? P_OK : 0;
    pflag[i] = f;
    if (f) qput(i, s);
  }
  if (f & P_OK) qput(i, b);
  if (pcnt[i] == 0) pb0[i] = b;
  if (++pcnt[i] < pneed[i]) return;
  if (!(f & P_OK)) {                                  /* short of room: whole note-offs only */
    if (((s & 0xF0) == 0x80 || ((s & 0xF0) == 0x90 && b == 0)) && qfree(i) >= 4) {
      qput(i, s); qput(i, pb0[i]); qput(i, b);
    }
  }
  pcnt[i] = 0;
  if (s >= 0xF0) { pst[i] = 0; pflag[i] = 0; } else pflag[i] = P_RUN;
}

/* sends at most one byte, plus decides whose turn it is */
static void mq_out(void) {
  u8 i, b, t;
  if (!TX_READY) return;
  t = MNOW;
  if ((u8)(t - tSt) >= T_STATUS) outSt = 0;                 /* a new status byte is due */
  if (owner == NOBODY) {
    i = lastIn ^ 1;
    if (qr[i] == qw[i]) { i = lastIn; if (qr[i] == qw[i]) return; }
    b = qpeek(i); qdrop(i);
    lastIn = i;
    if (b == 0xF7 || b < 0x80) return;                /* leftovers of a timed-out message */
    if (b == 0xF6) { outSt = 0; TX_PUT(b); return; }
    owner = i;
    left = (b == 0xF0) ? SYSEX : (b < 0xF0) ? (((b & 0xE0) == 0xC0) ? 1 : 2) : (b == 0xF2 ? 2 : 1);
    tOwn = t;
    if (b != outSt) { tSt = t; outSt = (b < 0xF0) ? b : 0; TX_PUT(b); return; }   /* else running status */
  }
  i = owner;
  if (qr[i] == qw[i]) {                               /* sender paused mid-message */
    if ((u8)(t - tOwn) >= (left == SYSEX ? T_SYSEX : T_NOTE)) {
      if (left == SYSEX) { TX_PUT(0xF7); }
      pcnt[i] = 0;
      if (pst[i] && pst[i] < 0xF0) pflag[i] = P_RUN;  /* next data starts a new message */
      else { pflag[i] &= P_SYX; pst[i] = 0; }
      owner = NOBODY;                                       /* outSt: expired long ago */
    }
    return;
  }
  b = qpeek(i);
  tOwn = t;
  if (left == SYSEX) {
    qdrop(i); TX_PUT(b);
    if (b == 0xF7) owner = NOBODY;
    return;
  }
  if (b & 0x80) { owner = NOBODY; outSt = 0; return; }     /* cut off: next status starts afresh */
  qdrop(i); TX_PUT(b);
  if (--left == 0) owner = NOBODY;
}
