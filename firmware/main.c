/* SPDX-License-Identifier: GPL-2.0-only
 * Class-compliant USB-MIDI firmware for the original MIDISPORT 2x2 (AN2131SC at 24 MHz).
 * Based on ezusbmidi, (c) 2001 Lars Doelle <lars.doelle@on-line.de>.
 *
 * The unit is in one of three modes:
 *   waiting    powered, no computer yet; MIDI input is followed but dropped
 *   interface  a computer has configured it (config != 0): USB <-> the two MIDI ports
 *   merger     never configured since power-on and 3 s have passed (merge == 1):
 *              IN A + IN B -> both outputs, see merge.h
 * The merger never starts once a computer has used the unit (everConf), until the power is cycled.
 *
 * USB is polled from the main loop. Interrupts only serve both UARTs (high priority) and
 * timer 0 (low priority: USB LED brightness and the 5 ms clock), so the LED never delays MIDI.
 * Each UART ring has one writer and one reader, so most accesses need no locking; EA, ES0 or
 * ES1 is cleared briefly where both sides touch the same variable. */
#include "an2131.h"

#define LED_MS      40               /* MIDI LEDs stay lit this long */
#define MERGE_DELAY 600              /* x 5 ms: merger starts after 3 s without a computer */
#define HOST_GONE   250              /* ms an input packet may wait before we call the host gone */
#define RT_SIZE     16               /* realtime ring; power of two */
#define RT_MASK     15

#define MEM __idata
static __data unsigned char inCnt;
static __bit mute;                        /* parse, but send nothing to the host */
static void emit(unsigned char h, unsigned char a, unsigned char b, unsigned char c) {
  if (mute) return;
  IN1BUF[inCnt] = h; IN1BUF[inCnt+1] = a; IN1BUF[inCnt+2] = b; IN1BUF[inCnt+3] = c;
  inCnt += 4;
}
#include "midi.h"
#define CODE static const __code
#include "usb_desc.h"

/* 256-byte rings: 8-bit indices wrap by themselves */
static __xdata volatile u8 rx0[256], rx1[256], tx0[256];
static __xdata __at(0x7D40) volatile u8 tx1[256];   /* buffers of unused endpoints 2-3 */
static __data volatile u8 rx0w, rx0r, rx1w, rx1r, tx0w, tx0r, tx1w, tx1r;
static volatile __bit tx0busy, tx1busy, ovf0, ovf1;
static __bit suspended, idle, owe0, owe1; /* owe: host still needs an F7 */
static volatile __bit merge;              /* standalone: IN A + IN B -> both outputs */
static volatile __bit spp;                /* song position from IN A not sent yet: hold start/continue */
static __bit everConf;                    /* a computer has used us since power-on */
static __xdata u8 rt[RT_SIZE];                 /* realtime from IN A, jumps the queue */
static __data volatile u8 rtw, rtr;
static __data volatile u8 t5;             /* 5 ms clock */
static __data u8 config, outPos, lastFrame, inStuck;
static __idata u8 led[4];                 /* In A, Out A, In B, Out B; ms left */

static void isr_uart0(void) __interrupt(4) __using(1) {
  if (RI0) {
    u8 b = SBUF0, n;
    RI0 = 0; n = rx0w + 1;
    if (merge && b >= 0xF8) {             /* clock, start, continue, stop */
      if ((b == 0xF8 || (b >= 0xFA && b <= 0xFC)) && (u8)(rtw - rtr) < RT_SIZE) { rt[rtw & RT_MASK] = b; rtw++; }
    } else {
      if (b == 0xF2) spp = 1;
      if (n != rx0r) { rx0[rx0w] = b; rx0w = n; } else ovf0 = 1;
    }
  }
  if (TI0) {
    TI0 = 0;
    if (tx0r != tx0w) { SBUF0 = tx0[tx0r]; tx0r++; } else tx0busy = 0;
  }
}
static void isr_uart1(void) __interrupt(7) __using(1) {
  if (RI1) {
    u8 b = SBUF1, n;
    RI1 = 0; n = rx1w + 1;
    if (merge && b >= 0xF8) ;             /* realtime: IN A only */
    else if (n != rx1r) { rx1[rx1w] = b; rx1w = n; } else ovf1 = 1;
  }
  if (TI1) {
    TI1 = 0;
    if (tx1r != tx1w) { SBUF1 = tx1[tx1r]; tx1r++; } else tx1busy = 0;
  }
}

/* USB LED breathing: 200 Hz PWM, at most 400 short interrupts per second.
 * Only this ISR writes OUTC once running; the main loop only prepares ledo. */
#define PWM_PERIOD 10000u                 /* timer 0 counts at 2 MHz = 5 ms */
static __data volatile u8 ledo = LEDS_OFF, onH, onL, offH, offL;
static volatile __bit pwmEn, pwmPhase, pwmFull;
static __data u8 brPhase, brDiv;
static __idata u8 brHold;
static __bit brDown;

static void isr_t0(void) __interrupt(1) __using(2) {
  if (pwmEn) {
    if (!pwmPhase) { OUTC = ledo & ~LED_USB; pwmPhase = 1; TH0 = onH; TL0 = onL; return; }
    OUTC = pwmFull ? (ledo & ~LED_USB) : ledo;
    TH0 = offH; TL0 = offL;
  } else { OUTC = ledo; TH0 = 0xD8; TL0 = 0xF0; }      /* 10000 counts = 5 ms */
  pwmPhase = 0; t5++;
}

static void breathe(void) {               /* every 8 ms: 4.1 s rise and fall + 0.7 s hold */
  unsigned q, d, t;
  if (brHold) { if (--brHold == 0) pwmFull = 0; return; }   /* hold at the top */
  if (brDown) { if (--brPhase == 0) brDown = 0; } else { if (++brPhase == 255) { brDown = 1; brHold = 90; pwmFull = 1; } }
  q = (unsigned)brPhase * brPhase;        /* half linear, half square; 8%..97% */
  d = 800 + (unsigned)brPhase * 17 + (q >> 4) + (q >> 7);
  q = 0u - d; t = 0u - (PWM_PERIOD - d);
  ET0 = 0;                                /* UART interrupts stay enabled */
  onH = q >> 8; onL = q; offH = t >> 8; offL = t;
  ET0 = 1;
}

static void mute_state(u8 p) {            /* keep running status, but never resume inside sysex */
  if (ps_cmd[p] >= 0xF0) { ps_cmd[p] = 0; ps_n[p] = 0; }
}
static void kick0(void) { ES0 = 0; if (!tx0busy && tx0r != tx0w) { tx0busy = 1; SBUF0 = tx0[tx0r]; tx0r++; } ES0 = 1; }
static void kick1(void) { ES1 = 0; if (!tx1busy && tx1r != tx1w) { tx1busy = 1; SBUF1 = tx1[tx1r]; tx1r++; } ES1 = 1; }

static void flush_in(void) {              /* drop MIDI input, but keep following it */
  if (ps_cmd[0] == 0xF0) owe0 = 1;
  if (ps_cmd[1] == 0xF0) owe1 = 1;
  mute = 1;
  if (ovf0) { EA = 0; rx0r = rx0w; ovf0 = 0; EA = 1; ps_abort(0); }   /* bytes lost: status unknown */
  if (ovf1) { EA = 0; rx1r = rx1w; ovf1 = 0; EA = 1; ps_abort(1); }
  while (rx0r != rx0w) { u8 b = rx0[rx0r]; rx0r++; ps_byte(0, b); }
  while (rx1r != rx1w) { u8 b = rx1[rx1r]; rx1r++; ps_byte(1, b); }
  mute = 0;
  mute_state(0); mute_state(1);
}

static void reset_eps(void) {
  IN1CS = BUSY;                           /* un-arm, clear stall */
  OUT1CS = 0;
  TOGCTL = TOG_IN1; TOGCTL = TOG_IN1 | TOG_RESET;           /* EP1 IN -> DATA0 */
  TOGCTL = TOG_OUT1; TOGCTL = TOG_OUT1 | TOG_RESET;           /* EP1 OUT -> DATA0 */
  inCnt = 0; outPos = 0; inStuck = 0; idle = 0; owe0 = owe1 = 0;
  if (!merge) {
    flush_in();
    EA = 0; tx0r = tx0w; tx1r = tx1w; EA = 1;
  }
  if (config) OUT1BC = 0;
}

static u8 send_desc(const __code u8 *d) {
  SUDPTRH = (unsigned)d >> 8; SUDPTRL = (unsigned)d & 0xFF;
  return 1;
}

#define QMEM __xdata
#define Q0AT 0x7B40                       /* buffers of unused endpoints 4-7 */
#define TX_READY (tx0r == tx0w && tx1r == tx1w)
static void tx_both(u8 b) {
  tx0[tx0w] = b; tx0w++; tx1[tx1w] = b; tx1w++;
  led[1] = led[3] = LED_MS;
  kick0(); kick1();
}
#define TX_PUT(b) tx_both(b)
#define MNOW t5
#include "merge.h"

static void merge_run(void) {
  if (ovf0) { EA = 0; rx0r = rx0w; ovf0 = 0; EA = 1; mq_in(0, 0xF7); }
  if (ovf1) { EA = 0; rx1r = rx1w; ovf1 = 0; EA = 1; mq_in(1, 0xF7); }
  if (spp) {                              /* everything from IN A sent? then it is out */
    EA = 0;
    if (rx0r == rx0w && qr[0] == qw[0] && owner != 0 && (pst[0] != 0xF2 || !(pflag[0] & P_OK))) spp = 0;
    EA = 1;
  }
  while (rtr != rtw && TX_READY) {
    u8 b = rt[rtr & RT_MASK];
    if (spp && (b == 0xFA || b == 0xFB)) break;
    tx_both(b); rtr++;
  }
  if (rx0r != rx0w) { u8 b = rx0[rx0r]; rx0r++; led[0] = LED_MS; mq_in(0, b); }
  if (rx1r != rx1w) { u8 b = rx1[rx1r]; rx1r++; led[2] = LED_MS; mq_in(1, b); }
  mq_out();
}
static void merge_start(void) {
  u8 i;
  flush_in(); pwmEn = 0; mq_reset(); rtr = rtw; spp = 0;
  merge = 1;
  for (i = 0; i < 2; i++)                 /* carry running status over */
    if (ps_cmd[i]) {
      pst[i] = ps_cmd[i]; pneed[i] = ps_need[i] - 1;
      if (ps_n[i] > 1) { pcnt[i] = 1; pb0[i] = ps_b1[i]; }   /* half a message: finish unsent */
      else pflag[i] = P_RUN;
    }
}
static void merge_stop(void) {            /* a computer took over: finish what is being sent */
  u8 t = t5, i;
  if (!merge) return;
  while (owner != 2 && left != 0xFF && (u8)(t5 - t) < 2) merge_run();
  t = t5;
  while (!TX_READY && (u8)(t5 - t) < 2) ;
  if (owner != 2 && left == 0xFF) tx_both(0xF7);
  t = t5;
  while (!TX_READY && (u8)(t5 - t) < 2) ; /* until handed to the UARTs, or reset_eps() drops it */
  merge = 0;
  for (i = 0; i < 2; i++) {               /* carry running status back */
    ps_cmd[i] = 0; ps_n[i] = 0;
    if (pst[i] && pst[i] < 0xF0) {
      ps_cmd[i] = ps_b0[i] = pst[i]; ps_need[i] = pneed[i] + 1; ps_n[i] = 1 + pcnt[i]; ps_b1[i] = pb0[i];
    }
  }
}

/* returns 1 if handled, 0 to stall */
static u8 setup(void) {
  u8 t = SETUP[0], v = SETUP[2], w = SETUP[4];
  if (t & 0x60) return 0;                 /* no class/vendor requests */
  switch (SETUP[1]) {
  case 0x00:                              /* GET_STATUS */
    IN0BUF[0] = IN0BUF[1] = 0;
    if (t == 0x82) {
      if (w == 0x81) IN0BUF[0] = IN1CS & 1;
      else if (w == 0x01) IN0BUF[0] = OUT1CS & 1;
      else if (w & 0x7F) return 0;
    } else if (t != 0x80 && t != 0x81) return 0;
    IN0BC = 2; return 1;
  case 0x01: case 0x03:                   /* CLEAR/SET_FEATURE(ENDPOINT_HALT) */
    if (t != 0x02 || v != 0) return 0;
    if (w == 0x81) {
      if (SETUP[1] == 3) IN1CS = EPSTALL;
      else { IN1CS = BUSY; inCnt = 0; TOGCTL = TOG_IN1; TOGCTL = TOG_IN1 | TOG_RESET; }
      return 1;
    }
    if (w == 0x01) {
      if (SETUP[1] == 3) OUT1CS = EPSTALL;
      else { OUT1CS = 0; TOGCTL = TOG_OUT1; TOGCTL = TOG_OUT1 | TOG_RESET; outPos = 0; if (config) OUT1BC = 0; }
      return 1;
    }
    return (w & 0x7F) == 0;
  case 0x06:                              /* GET_DESCRIPTOR */
    if (t != 0x80) return 0;
    switch (SETUP[3]) {
    case 1: return send_desc(dev_desc);
    case 2: return v ? 0 : send_desc(cfg_desc);
    case 3:
      switch (v) {
      case 0: return send_desc(str0);
      case 1: return send_desc(str1);
      case 2: return send_desc(str2);
      case 3: return send_desc(str3);
      case 4: return send_desc(str4);
      case 5: return send_desc(str5);
      }
    }
    return 0;
  case 0x08: IN0BUF[0] = config; IN0BC = 1; return 1;
  case 0x09:
    if (v > 1) return 0;
#ifndef FORCE_MERGE
    if (v) {
      everConf = 1;
      if (merge) { merge_stop(); flush_in(); }
    }
#endif
    config = v; reset_eps(); return 1;
  case 0x0A:
    if (!config || w > 1) return 0;
    IN0BUF[0] = 0; IN0BC = 1; return 1;
  case 0x0B:
    if (!config || v || w > 1) return 0;
    if (w == 1) reset_eps();
    return 1;
  }
  return 0;
}

static void midi_in(void) {               /* UART -> USB */
  u8 again;
  if (IN1CS & BUSY) { if (idle) flush_in(); return; }   /* nobody reads: keep dropping */
  inStuck = 0;
  if (idle) { idle = 0; flush_in(); inCnt = 0; }  /* host was away: drop stale input */
  if (owe0) { owe0 = 0; emit(0x05, 0xF7, 0, 0); }
  if (owe1) { owe1 = 0; emit(0x15, 0xF7, 0, 0); }
  if (ovf0) { EA = 0; rx0r = rx0w; ovf0 = 0; EA = 1; ps_abort(0); }
  if (ovf1) { EA = 0; rx1r = rx1w; ovf1 = 0; EA = 1; ps_abort(1); }
  do {                                    /* alternate ports, one byte each */
    again = 0;
    if (inCnt <= 56 && rx0r != rx0w) {
      u8 b = rx0[rx0r]; rx0r++; if (b != 0xFE) led[0] = LED_MS; ps_byte(0, b); again = 1; }
    if (inCnt <= 56 && rx1r != rx1w) {
      u8 b = rx1[rx1r]; rx1r++; if (b != 0xFE) led[2] = LED_MS; ps_byte(1, b); again = 1; }
  } while (again);
  if (inCnt) { u8 n = inCnt; inCnt = 0; IN1BC = n; }
}

static const __code u8 cinlen[16] = {0,0,2,3, 3,1,2,3, 3,3,3,3, 2,2,3,1};

static void midi_out(void) {              /* USB -> UART */
  u8 n;
  if (OUT1CS & (BUSY | EPSTALL)) return;
  n = OUT1BC & 0x7C;
  while (outPos < n) {
    u8 h = OUT1BUF[outPos], len = cinlen[h & 15], i = outPos + 1;
    h >>= 4;
    if (h == 0) {
      if ((u8)(tx0r - tx0w - 1) < len) break;
      while (len--) { tx0[tx0w] = OUT1BUF[i++]; tx0w++; }
      led[1] = LED_MS;
      kick0();
    } else if (h == 1) {
      if ((u8)(tx1r - tx1w - 1) < len) break;
      while (len--) { tx1[tx1w] = OUT1BUF[i++]; tx1w++; }
      led[3] = LED_MS;
      kick1();
    }
    outPos += 4;
  }
  if (outPos >= n) { outPos = 0; OUT1BC = 0; }
}

static void go_idle(void) {               /* host stopped reading: replace the old packet by an empty one */
  if (idle) return;
  idle = 1;
  IN1CS = BUSY; IN1BC = 0;                /* un-arm, then arm zero bytes */
}

static void tick(void) {                  /* once per USB frame (1 ms) */
  u8 o = LEDS_OFF, i;
  for (i = 0; i < 4; i++) if (led[i]) led[i]--;
  if (!(++brDiv & 7)) breathe();
  pwmEn = config != 0;
  if (led[0]) o &= ~LED_IN_A;
  if (led[1]) o &= ~LED_OUT_A;
  if (led[2]) o &= ~LED_IN_B;
  if (led[3]) o &= ~LED_OUT_B;
  ledo = o;
  if (IN1CS & BUSY) { if (inStuck < HOST_GONE) inStuck++; else go_idle(); }
}

static void merge_tick(void) {            /* every 5 ms while merging: LEDs, double blink */
  static __data u8 bl, o; u8 i;
  o = LEDS_OFF;
  for (i = 0; i < 4; i++) led[i] = led[i] > 5 ? led[i] - 5 : 0;
  if (++bl >= 250) bl = 0;                /* 1.25 s cycle */
  if (bl < 20 || (bl >= 40 && bl < 60)) o &= ~LED_USB;
  if (led[0]) o &= ~LED_IN_A;
  if (led[1]) o &= ~LED_OUT_A;
  if (led[2]) o &= ~LED_IN_B;
  if (led[3]) o &= ~LED_OUT_B;
  pwmEn = 0; ledo = o;
}

static void delay_ms(unsigned n) {        /* approximate */
  volatile u8 k;
  while (n--) for (k = 0; k < 250; k++) ;
}

void main(void) {
  u8 lastT5 = 0; static __idata unsigned waited;
#ifdef SIM_ALONE
  static __idata unsigned simT;
#endif
  waited = 0;
  EA = 0;
  PORTCCFG = 0x03; OUTC = LEDS_OFF; OEC = 0x7E;   /* as stock: RXD0 in, TXD0 + LEDs out */
  PORTBCFG = 0x0C; OUTB = 0x01; OEB = 0x09;   /* as stock: RXD1 in, TXD1 + PB0 out */
  CPUCS = 0x02;                               /* CLK24 output on, as stock */
  TMOD = 0x21; TH1 = TL1 = 0xFE; TR1 = 1;     /* 31250 baud */
  SCON0 = 0x50; SCON1 = 0x50;
  USBPAIR = 0; IN07VAL = 0x03; OUT07VAL = 0x03;
  IN1CS = BUSY; OUT1CS = 0;

  USBCS &= ~0x04; USBCS |= 0x08; USBCS |= 0x02;  /* detach, RENUM */
  delay_ms(300);
  USBIRQ = 0xFF;
#ifndef SIM_ALONE
  USBCS &= ~0x08; USBCS |= 0x04;                 /* attach */
#endif
  OUTB = 0x00;
  IP = 0x50;                                     /* UART0 + UART1 high, timer 0 low */
  onH = offH = 0xF0; onL = offL = 0; TH0 = 0xF0; TL0 = 0; TR0 = 1; ET0 = 1;
  ES0 = 1; ES1 = 1; EA = 1;

  for (;;) {
    u8 irq = USBIRQ;
    if (irq & IRQ_RESET) { USBIRQ = IRQ_RESET; config = 0; suspended = 0; reset_eps(); }
    if (irq & IRQ_SUSPEND) { USBIRQ = IRQ_SUSPEND; if (!merge) { suspended = 1; pwmEn = 0; ledo = LEDS_OFF; if (config && (IN1CS & BUSY)) go_idle(); } }
    if (irq & IRQ_SUDAV) {
      USBIRQ = IRQ_SUDAV;
      if (setup()) EP0CS = HSNAK; else EP0CS = HSNAK | EPSTALL;
    }
    if (USBFRAMEL != lastFrame) {
      lastFrame = USBFRAMEL;
      if (suspended) { suspended = 0; if (!merge) flush_in(); }
      if (!merge) tick();
    }
    if (t5 != lastT5) {
      lastT5 = t5;
      if (merge) merge_tick();
      else if (!everConf) {
        if (waited < MERGE_DELAY) waited++;       /* 3 s */
        else merge_start();
      }
#ifdef SIM_ALONE
      if (simT < 2400 && ++simT == 2400) { USBCS &= ~0x08; USBCS |= 0x04; }  /* test build: attach after 12 s */
#endif
    }
    if (merge) merge_run();
    else if (config) {
      if (suspended) flush_in(); else midi_in();
      midi_out();
    } else flush_in();
  }
}
