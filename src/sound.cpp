#include <Arduino.h>
#include "sound.h"

#if defined(__AVR__)
//  16bit Timers in a fast 8bit PWM mode, without prescaler
#define START16(n, ch) \
    TCCR##n##A = _BV(COM##n##ch##1) | _BV(WGM##n##0); \
    TCCR##n##B = _BV(WGM##n##2) | _BV(CS##n##0)
// Timer2 in a fast 8bit PWM mode, without prescaler
#define START2(ch) \
    TCCR2A = _BV(COM2##ch##1) | _BV(WGM21) | _BV(WGM20); \
    TCCR2B = _BV(CS20)
#endif

void soundOff(int pin) {
#if defined(__AVR__)
    switch (digitalPinToTimer(pin)) {
#ifdef TCCR1A
    case TIMER1A: TCCR1A &= ~_BV(COM1A1); break;
    case TIMER1B: TCCR1A &= ~_BV(COM1B1); break;
#endif
#ifdef TCCR2A
    case TIMER2A: TCCR2A &= ~_BV(COM2A1); break;
    case TIMER2B: TCCR2A &= ~_BV(COM2B1); break;
#endif
#ifdef TCCR3A
    case TIMER3A: TCCR3A &= ~_BV(COM3A1); break;
#endif
#ifdef TCCR5A
    case TIMER5A: TCCR5A &= ~_BV(COM5A1); break;
    case TIMER5B: TCCR5A &= ~_BV(COM5B1); break;
    case TIMER5C: TCCR5A &= ~_BV(COM5C1); break;
#endif
    }
#elif defined(ESP32)
    dacWrite(pin, 0);
#else
    analogWrite(pin, 0);
#endif
}

void soundOn(int pin) {
#if defined(__AVR__)
    sound(pin, 0);
    switch (digitalPinToTimer(pin)) {
#ifdef TCCR1A
    case TIMER1A: START16(1, A); break;
    case TIMER1B: START16(1, B); break;
#endif
#ifdef TCCR2A
    case TIMER2A: START2(A); break;
    case TIMER2B: START2(B); break;
#endif
#ifdef TCCR3A
    case TIMER3A: START16(3, A); break;
#endif
#ifdef TCCR5A
    case TIMER5A: START16(5, A); break;
    case TIMER5B: START16(5, B); break;
    case TIMER5C: START16(5, C); break;
#endif
    }
#elif defined(ESP8266)
    analogWriteFreq(12000);
    analogWriteRange(PWM_TOP);
#endif
}

void sound(int pin, byte b) {
    b &= 15;
#if defined(__AVR__)
    byte duty = b * 17;    // 0..15 -> 0..255
    switch (digitalPinToTimer(pin)) {
#ifdef TCCR1A
    case TIMER1A: OCR1A = duty; break;
    case TIMER1B: OCR1B = duty; break;
#endif
#ifdef TCCR2A
    case TIMER2A: OCR2A = duty; break;
    case TIMER2B: OCR2B = duty; break;
#endif
#ifdef TCCR3A
    case TIMER3A: OCR3A = duty; break;
#endif
#ifdef TCCR5A
    case TIMER5A: OCR5A = duty; break;
    case TIMER5B: OCR5B = duty; break;
    case TIMER5C: OCR5C = duty; break;
#endif
    }
#elif defined(ESP32)
    dacWrite(pin, b * 8);
#else
    analogWrite(pin, b*8);
#endif
}
