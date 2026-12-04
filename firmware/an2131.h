/* SPDX-License-Identifier: GPL-2.0-only
 * AN2131 (EZ-USB) registers used by this firmware, and the board's LEDs.
 * Based on ezusbmidi, (c) 2001 Lars Doelle <lars.doelle@on-line.de>. */
#ifndef AN2131_H
#define AN2131_H

#define XR(a,n) __xdata __at(a) volatile unsigned char n
XR(0x7F92,CPUCS); XR(0x7F94,PORTBCFG); XR(0x7F95,PORTCCFG); XR(0x7F97,OUTB); XR(0x7F98,OUTC);
XR(0x7F9D,OEB); XR(0x7F9E,OEC); XR(0x7FAB,USBIRQ); XR(0x7FB4,EP0CS); XR(0x7FB5,IN0BC);
XR(0x7FB6,IN1CS); XR(0x7FB7,IN1BC); XR(0x7FC6,OUT1CS); XR(0x7FC7,OUT1BC);
XR(0x7FD4,SUDPTRH); XR(0x7FD5,SUDPTRL); XR(0x7FD6,USBCS); XR(0x7FD7,TOGCTL); XR(0x7FD8,USBFRAMEL);
XR(0x7FDD,USBPAIR); XR(0x7FDE,IN07VAL); XR(0x7FDF,OUT07VAL);
__xdata __at(0x7E40) volatile unsigned char OUT1BUF[64];
__xdata __at(0x7E80) volatile unsigned char IN1BUF[64];
__xdata __at(0x7F00) volatile unsigned char IN0BUF[64];
__xdata __at(0x7FE8) volatile unsigned char SETUP[8];
__sfr __at(0x8A) TL0; __sfr __at(0x8C) TH0; __sfr __at(0xB8) IP;
__sfr __at(0x89) TMOD; __sfr __at(0x8B) TL1; __sfr __at(0x8D) TH1;
__sfr __at(0x98) SCON0; __sfr __at(0x99) SBUF0; __sfr __at(0xC0) SCON1; __sfr __at(0xC1) SBUF1;
__sbit __at(0x8C) TR0; __sbit __at(0xA9) ET0;
__sbit __at(0x8E) TR1; __sbit __at(0x98) RI0; __sbit __at(0x99) TI0;
__sbit __at(0xC0) RI1; __sbit __at(0xC1) TI1;
__sbit __at(0xAC) ES0; __sbit __at(0xAE) ES1; __sbit __at(0xAF) EA;

#define EPSTALL 0x01             /* IN1CS, OUT1CS, EP0CS: stall */
#define BUSY    0x02             /* IN1CS, OUT1CS: owned by the USB side */
#define HSNAK   0x02             /* EP0CS: finish the status stage */

#define IRQ_SUDAV   0x01         /* USBIRQ: setup packet arrived */
#define IRQ_SUSPEND 0x08         /* USBIRQ */
#define IRQ_RESET   0x10         /* USBIRQ */

/* TOGCTL: select an endpoint, then reset its data toggle to DATA0 */
#define TOG_IN1  0x11
#define TOG_OUT1 0x01
#define TOG_RESET 0x20

/* Port C: LEDs, active low */
#define LED_USB   0x40
#define LED_IN_A  0x20
#define LED_OUT_A 0x10
#define LED_IN_B  0x08
#define LED_OUT_B 0x04
#define LEDS_OFF  0x7C


#endif
