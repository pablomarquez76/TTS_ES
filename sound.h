#ifndef __SOUND_H__
#define __SOUND_H__

void soundOff(int pin);
void soundOn(int pin);
void sound(int pin, byte b);

constexpr uint16_t PWM_TOP = 600;

#endif
