/* SPDX-License-Identifier: GPL-2.0-only
 * MIDI byte stream -> USB-MIDI event parser, shared by the firmware and the host tests.
 * Derived in concept from ezusbmidi, (c) 2001 Lars Doelle.
 * The includer defines MEM (storage class) and emit(cin | cable << 4, b0, b1, b2).
 * One input byte emits at most two events. */
typedef unsigned char u8;
/* per port: status, bytes held (incl. status), bytes needed, first two bytes */
static MEM u8 ps_cmd[2], ps_n[2], ps_need[2], ps_b0[2], ps_b1[2];

/* sysex in progress is closed with F7 so the host stays in sync */
static void ps_abort(u8 p) {
  if (ps_cmd[p] == 0xF0) {
    u8 n = ps_n[p], c = p << 4;
    if (n == 0)      emit(c | 5, 0xF7, 0, 0);
    else if (n == 1) emit(c | 6, ps_b0[p], 0xF7, 0);
    else             emit(c | 7, ps_b0[p], ps_b1[p], 0xF7);
  }
  ps_cmd[p] = 0; ps_n[p] = 0;
}

static void ps_byte(u8 p, u8 b) {
  u8 c = p << 4, n;
  if (b >= 0xF8) {                         /* realtime: never disturbs a message */
    if (b != 0xF9 && b != 0xFD) emit(c | 0x0F, b, 0, 0);
    return;
  }
  if (b & 0x80) {
    if (b == 0xF7) { ps_abort(p); return; } /* stray F7 is ignored */
    ps_abort(p);
    if (b == 0xF6) { emit(c | 5, b, 0, 0); return; }
    if (b == 0xF4 || b == 0xF5) return;
    ps_cmd[p] = b; ps_b0[p] = b; ps_n[p] = 1;
    if (b < 0xF0) ps_need[p] = ((b & 0xE0) == 0xC0) ? 2 : 3;
    else          ps_need[p] = (b == 0xF1 || b == 0xF3) ? 2 : 3;
    return;
  }
  if (!ps_cmd[p]) return;                  /* data without status: drop */
  n = ps_n[p];
  if (n == 0)      { ps_b0[p] = b; ps_n[p] = 1; return; }
  if (n == 1 && ps_need[p] == 3) { ps_b1[p] = b; ps_n[p] = 2; return; }
  /* message complete */
  if (ps_cmd[p] == 0xF0)      { emit(c | 4, ps_b0[p], ps_b1[p], b); ps_n[p] = 0; return; }
  if (ps_cmd[p] > 0xF0) {
    if (n == 1) emit(c | 2, ps_b0[p], b, 0); else emit(c | 3, ps_b0[p], ps_b1[p], b);
    ps_cmd[p] = 0; ps_n[p] = 0; return;
  }
  if (n == 1) emit(c | (ps_cmd[p] >> 4), ps_b0[p], b, 0);
  else        emit(c | (ps_cmd[p] >> 4), ps_b0[p], ps_b1[p], b);
  ps_n[p] = 1;                             /* keep running status */
}
