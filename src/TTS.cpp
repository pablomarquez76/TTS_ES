/** 
 * Text To Speech synthesis library 
 * Copyright (c) 2008 Clive Webster.  All rights reserved.
 *
 * Nov. 29th 2009 - Modified to work with Arduino by Gabriel Petrut:
 * The Text To Speech library uses Timer1 to generate the PWM
 * output on digital pin 10. The output signal needs to be fed
 * to an RC filter then through an amplifier to the speaker.
 * http://www.tehnorama.ro/minieric-modulul-de-control-si-sinteza-vocala/
 * 
 * Modified to allow use of different PWM pins by Stephen Crane.
 * Modified for Timer5 on Arduino Mega2560 by Peter Dambrowsky.
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <Arduino.h>
#include "TTS.h"
#include "english.h"
#include "sound.h"

#define NUM_VOCAB sizeof(s_vocab) / sizeof(VOCAB)
#define NUM_PHONEME sizeof(s_phonemes) / sizeof(PHONEME)

// Random number seed
static byte seed0;
static byte seed1;
static byte seed2;

static char phonemes[128];
static char modifier[sizeof(phonemes)];  // must be same size as 'phonemes'

// Lookup user specified pitch changes
static const byte PROGMEM PitchesP[] = { 1, 2, 4, 6, 8, 10, 13, 16 };

uint8_t regionN = 0;

static inline char mayus(char c) {
  return (c >= 'a' && c <= 'z') ? c - 32 : c;
}
static inline bool esFuerte(char c) {
  return c == 'A' || c == 'E' || c == 'O';
}
static inline bool esVocal(char c) {
  return esFuerte(c) || c == 'I' || c == 'U';
}
static inline bool finPalabra(char c) {
  return c == 0 || strchr(" -,;.?!\r\n", c) != nullptr;
}

// Segundo byte UTF-8 (después de 0xC3): índice 0..4 para Á É Í Ó Ú, o -1
static int tilde(uint8_t c) {
  switch (c | 0x20) {  // unifica mayúscula y minúscula
    case 0xA1: return 0;
    case 0xA9: return 1;
    case 0xAD: return 2;
    case 0xB3: return 3;
    case 0xBA: return 4;
    default: return -1;
  }
}

// ¿Sigue una E o una I (con o sin tilde)?
static bool sigueEI(const char* s) {
  char c = mayus(s[0]);
  if (c == 'E' || c == 'I') return true;
  if ((uint8_t)c != 0xC3) return false;
  int t = tilde(s[1]);
  return t == 1 || t == 2;
}

// Posición de la vocal acentuada de una palabra SIN tilde (-1 si no corresponde).
// Recorre la palabra una sola vez, contando núcleos silábicos.
static int posicionAcento(const char* p) {
  int ult = -1, ant = -1;
  bool enNucleo = false, tieneFuerte = false;
  char prev = 0, ultimo = 0;
  int i = 0;
  for (; !finPalabra(p[i]); i++) {
    char c = mayus(p[i]);
    if ((uint8_t)c == 0xC3 && tilde(p[i + 1]) >= 0) return -1;  // ya tiene tilde
    bool uMuda = c == 'U' && (prev == 'Q' || prev == 'G') && sigueEI(p + i + 1);
    if (esVocal(c) && !uMuda) {
      bool fuerte = esFuerte(c);
      if (!enNucleo || (fuerte && tieneFuerte)) {  // sílaba nueva o hiato
        ant = ult;
        ult = i;
        tieneFuerte = fuerte;
      } else if (fuerte || !tieneFuerte) {  // diptongo
        ult = i;
        tieneFuerte = fuerte;
      }
      enNucleo = true;
    } else {
      enNucleo = false;
    }
    prev = ultimo = c;
  }
  return (ultimo == 'N' || ultimo == 'S' || esVocal(ultimo)) ? ant : ult;
}

// Reemplaza cada letra aislada (entre separadores) por su nombre.
// Devuelve false si el texto expandido no entró completo.
static bool expandirLetras(const char* txt, char* out, size_t max) {
  // A..Z. nullptr = se deja igual (A, E, O, U ya suenan bien; Y se trata aparte)
  static const char* const NOMBRE[26] = {
    nullptr, "bé", "cé", "dé", nullptr, "efe", "gé", "hache", "í", "jota",
    "ká", "ele", "eme", "ene", nullptr, "pé", "cú", "erre", "ese", "té",
    nullptr, "vé", "doble vé", "equis", nullptr, "zeta"
  };

  size_t n = 0;
  for (size_t i = 0; txt[i];) {
    const char c = mayus(txt[i]);
    const uint8_t b = txt[i + 1];
    const bool esEnie = (uint8_t)c == 0xC3 && (b | 0x20) == 0xB1;
    const size_t largo = esEnie ? 2 : 1;  // la ñ ocupa 2 bytes
    const bool aislada = (i == 0 || finPalabra(txt[i - 1])) && finPalabra(txt[i + largo]);
    const char* nombre = nullptr;

    if (aislada && esEnie) nombre = "eñe";
    else if (aislada && c >= 'A' && c <= 'Z') {
      nombre = NOMBRE[c - 'A'];
      if (c == 'V' && regionN == 1) nombre = "uve";
      if (c == 'W' && regionN == 1) nombre = "uve doble";
      if (c == 'Y') {
        // Seguida de otra palabra es la conjunción ("vos y yo").
        // Se deletrea si no le sigue ninguna ("la y", "x, y, z").
        size_t j = i + 1;
        while (txt[j] == ' ') j++;
        if (finPalabra(txt[j])) nombre = "i griega";
      }
    }

    const char* origen = nombre ? nombre : txt + i;
    const size_t len = nombre ? strlen(nombre) : largo;
    if (n + len >= max) {
      out[n] = 0;
      return false;
    }
    memcpy(out + n, origen, len);
    n += len;
    i += largo;
  }
  out[n] = 0;
  return true;
}

/**
 * Enter:
 * txt => Spanish text in upper case
 * fonema => address to return result
 * return 1 if ok, or 0 if error
 */
static int textToPhonemes(const char* txt, char* fonema) {
  static const size_t max = 128;
  static const char* const VOCAL_TILDE[] = { "AA4", "EH4", "EE4", "O4", "UX4" };
  static const char* const DIGITO[] = {
    nullptr, "UX4NO ", "DO4S ", "THREH4S ", "KUWAA4THRO ",
    nullptr, "SEH4EES ", "SEEEH4THEH ", "O4CHO ", "NUXEH4VEH "
  };

  if (max == 0) return 0;
  char expandido[128];
  const bool completo = expandirLetras(txt, expandido, sizeof(expandido));
  txt = expandido;
  size_t n = 0;
  bool entra = true;
  auto poner = [&](const char* s) {
    size_t len = strlen(s);
    if (entra && n + len < max) {
      memcpy(fonema + n, s, len);
      n += len;
    } else {
      entra = false;
    }
  };

  const char* seseo = regionN == 1 ? "TH" : "S";
  const char* yeismo = regionN == 0 ? "SH" : "Y";
  bool inicio = true;
  int acento = -1;

  for (int i = 0; txt[i] && entra; i++) {
    const char c = mayus(txt[i]);
    const char sig = mayus(txt[i + 1]);
    const bool separador = finPalabra(c);

    if (!separador && inicio) {
      int p = posicionAcento(txt + i);
      acento = p < 0 ? -1 : i + p;
    }
    inicio = separador;
    const int actual = i;

    switch (c) {
      case 'A': poner("AE"); break;
      case 'E': poner("EH"); break;
      case 'I': poner("EE"); break;
      case 'O': poner("O"); break;
      case 'U': poner("UX"); break;
      case 'B': poner("V"); break;
      case 'D': poner("D"); break;
      case 'M': poner("M"); break;
      case 'T': poner("TH"); break;
      case 'X': poner("KS"); break;
      case 'J': poner("/H"); break;
      case 'Z': poner(seseo); break;


      case 'F':
      case 'K':
      case 'P':
      case 'V':
      case 'W':
      case '-':
      case ',':
      case '.':
      case '?':
        {
          const char s[] = { c, 0 };
          poner(s);
          break;
        }

      case ' ': poner(" "); break;
      case 'S': poner("S"); break;
      case 'N': poner("N"); break;
      case 'R':
        {
          const char ant = i ? mayus(txt[i - 1]) : ' ';
          if (sig == 'R' || finPalabra(ant) || strchr("NLS", ant)) {
            poner("RR");  // vibrante: "rr"
            if (sig == 'R') i++;
          } else {
            poner("R");  // vibrante simple
          }
          break;
        }

      case 'L':
        if (sig == 'L') {
          poner(yeismo);
          i++;
        } else poner("L");
        break;

      case 'C':
        if (sigueEI(txt + i + 1)) poner(seseo);
        else if (sig == 'H') {
          poner("CH");
          i++;
        } else poner("K");
        break;

      case 'G':
        if (sigueEI(txt + i + 1)) poner("/H");
        else {
          poner("G");
          if (sig == 'U' && sigueEI(txt + i + 2)) i++;  // U muda
        }
        break;

      case 'Q':
        poner("K");
        if (sig == 'U' && sigueEI(txt + i + 2)) i++;
        break;

      case 'Y':
        if (esVocal(sig) || ((uint8_t)sig == 0xC3 && tilde(txt[i + 2]) >= 0)) poner(yeismo);
        else poner("EE");
        break;

      case ';':
      case '!': poner("."); break;
      case '\r':
      case '\n': poner(" "); break;

      case '0':
        poner(seseo);
        poner("EH4RO ");
        break;
      case '5':
        poner(seseo);
        poner("EE4NKO ");
        break;
      case '1':
      case '2':
      case '3':
      case '4':
      case '6':
      case '7':
      case '8':
      case '9': poner(DIGITO[c - '0']); break;

      case '\xC3':
        {
          const uint8_t b = txt[i + 1];
          if (!b) break;  // UTF-8 cortado
          const int t = tilde(b);
          if (t >= 0) poner(VOCAL_TILDE[t]);
          else if ((b | 0x20) == 0xB1) poner("NEE");  // Ñ
          else if ((b | 0x20) == 0xBC) poner("UX");   // Ü
          i++;
          break;
        }
    }
    if (actual == acento) poner("4");
  }

  fonema[n] = 0;
  Serial.println(fonema);
  return (entra && completo ? 1 : 0);
}

//------------------------------------------------------------------------------------------
/**
 * Convert phonemes to data string
 * Enter: textp = phonemes string
 * Return: phonemes = string of sound data
 *	   modifier = 2 bytes per sound data
 */
static int phonemesToData(const char* textp, const PHONEME* phoneme) {
  unsigned int phonemeOut = 0;   // offset into the phonemes array
  unsigned int modifierOut = 0;  // offset into the modifiers array
  unsigned int L81 = 0;          // attenuate
  unsigned int L80 = 16;

  while (*textp) {
    // P20: Get next phoneme
    boolean anyMatch = false;
    int longestMatch = 0;
    int numOut = 0;  // The number of bytes copied to the output for the longest match

    // Get next phoneme, P2
    for (unsigned int ph = 0; ph < NUM_PHONEME; ph++) {
      int numChars;

      // Locate start of next phoneme
      const byte* ph_text = (const byte*)pgm_read_ptr(&phoneme[ph].txt);

      // Set 'numChars' to the number of characters
      // that we match against this phoneme
      for (numChars = 0; textp[numChars]; numChars++) {

        // get next input character and make lower case
        char nextChar = textp[numChars];
        if (nextChar >= 'A' && nextChar <= 'Z')
          nextChar = nextChar - 'A' + 'a';

        if (nextChar != pgm_read_byte(ph_text + numChars))
          break;
      }

      // if not the longest match so far then ignore
      if (numChars <= longestMatch)
        continue;

      // partial phoneme match
      if (pgm_read_byte(ph_text + numChars))
        continue;

      // P7: we have matched the whole phoneme
      longestMatch = numChars;

      // Copy phoneme data to 'phonemes'
      const byte* ph_ph = (const byte*)pgm_read_ptr(&phoneme[ph].phoneme);
      for (numOut = 0; pgm_read_byte(ph_ph + numOut); numOut++)
        phonemes[phonemeOut + numOut] = pgm_read_byte(ph_ph + numOut);

      L81 = pgm_read_byte(&phoneme[ph].attenuate) + '0';
      anyMatch = true;  // phoneme match found

      modifier[modifierOut] = -1;
      modifier[modifierOut + 1] = 0;

      // Get char from text after the phoneme and test if it is a numeric
      if (textp[longestMatch] >= '0' && textp[longestMatch] <= '9') {
        // Pitch change requested
        modifier[modifierOut] = pgm_read_byte(&PitchesP[textp[longestMatch] - '1']);
        modifier[modifierOut + 1] = L81;
        longestMatch++;
      }
      // P10
      if (L81 != '0' && L81 != L80 && modifier[modifierOut] >= 0) {
        modifier[modifierOut - 2] = modifier[modifierOut];
        modifier[modifierOut - 1] = '0';
        continue;
      }
      // P11
      if ((textp[longestMatch - 1] | 0x20) == 0x20) {
        // end of input string or a space
        modifier[modifierOut] = (modifierOut == 0) ? 16 : modifier[modifierOut - 2];
      }
    }  // next phoneme

    // p13
    L80 = L81;
    if (longestMatch == 0 && !anyMatch)
      return 0;

    // Move over the bytes we have copied to the output
    phonemeOut += numOut;

    if (phonemeOut > sizeof(phonemes) - 16)
      return 0;

    // P16

    // Copy the modifier setting to each sound data element for this phoneme
    if (numOut > 2)
      for (int count = 0; count != numOut; count += 2) {
        modifier[modifierOut + count + 2] = modifier[modifierOut + count];
        modifier[modifierOut + count + 3] = 0;
      }
    modifierOut += numOut;

    //p21
    textp += longestMatch;
  }

  phonemes[phonemeOut++] = 'z';
  phonemes[phonemeOut++] = 'z';
  phonemes[phonemeOut++] = 'z';
  phonemes[phonemeOut++] = 'z';

  while (phonemeOut < sizeof(phonemes))
    phonemes[phonemeOut++] = 0;

  while (modifierOut < sizeof(modifier)) {
    modifier[modifierOut++] = -1;
    modifier[modifierOut++] = 0;
  }

  return 1;
}

static void pause(byte d) {
  delayMicroseconds(d * 6);
}

static void delay2(byte d) {
  delayMicroseconds(d * 3127);
}

/*
 * Generate a random number
 */
static byte random2(void) {
  byte tmp = (seed0 & 0x48) + 0x38;
  seed0 <<= 1;
  if (seed1 & 0x80)
    seed0++;
  seed1 <<= 1;
  if (seed2 & 0x80)
    seed1++;
  seed2 <<= 1;
  if (tmp & 0x40)
    seed2++;
  return seed0;
}

static byte playTone(int pin, byte soundNum, byte soundPos, char pitch1, char pitch2, byte count, byte volume) {
  const byte* soundData = &SoundData[soundNum * 0x40];
  while (count-- > 0) {
    byte s = pgm_read_byte(&soundData[soundPos & 0x3fu]);
    sound(pin, s & volume);
    pause(pitch1);
    sound(pin, (s >> 4) & volume);
    pause(pitch2);

    soundPos++;
  }
  return soundPos & 0x3fu;
}

static void play(int pin, byte duration, byte soundNumber) {
  while (duration--)
    playTone(pin, soundNumber, random2(), 7, 7, 10, 15);
}

/******************************************************************************
 * User API
 ******************************************************************************/
TTS::TTS(int p) {
#if defined(ESP32)
  if (p == 25 || p == 26) pin = p;
  else pin = 25;
#else
  pin = p;
#endif
  defaultPitch = 7;
#ifdef __AVR__
  pinMode(pin, OUTPUT);
#endif
}

/*
 * Speak a string of phonemes
 */
void TTS::sayPhonemes(const char* textp) {
  byte phonemeIn,           // offset into text
    byte2, modifierIn,      // offset into stuff in modifier
    punctuationPitchDelta;  // change in pitch due to fullstop or question mark
  char byte1;
  char phoneme;
  const SOUND_INDEX* soundIndex;
  byte sound1Num;   // Sound data for the current phoneme
  byte sound2Num;   // Sound data for the next phoneme
  byte sound2Stop;  // Where the second sound should stop
  char pitch1;      // pitch for the first sound
  char pitch2;      // pitch for the second sound
  short i;
  byte sound1Duration;  // the duration for sound 1

  if (phonemesToData(textp, s_phonemes)) {
    // phonemes has list of sound bytes
    soundOn(pin);

    // initialise random number seed
    seed0 = 0xecu;
    seed1 = 7;
    seed2 = 0xcfu;

    // _630C
    byte1 = 0;
    punctuationPitchDelta = 0;

    // Q19
    for (phonemeIn = 0, modifierIn = 0; phonemes[phonemeIn]; phonemeIn += 2, modifierIn += 2) {
      byte duration;  // duration from text line
      byte soundPos;  // offset into sound data
      byte fadeSpeed = 0;

      phoneme = phonemes[phonemeIn];
      if (phoneme == 'z') {
        delay2(15);
        continue;
      } else if (phoneme == '#') {
        continue;
      } else {

        // Collect info on sound 1
        soundIndex = &SoundIndex[phoneme - 'A'];
        sound1Num = pgm_read_byte(&soundIndex->SoundNumber);
        byte1 = pgm_read_byte(&soundIndex->byte1);
        byte2 = pgm_read_byte(&soundIndex->byte2);

        duration = phonemes[phonemeIn + 1] - '0';  // Get duration from the input line
        if (duration != 1)
          duration <<= 1;

        duration += 6;  // scaled duration from the input line (at least 6)
        sound2Stop = 0x40 >> 1;

        pitch1 = modifier[modifierIn];
        if (modifier[modifierIn + 1] == 0 || pitch1 == -1) {
          pitch1 = 10;
          duration -= 6;
        } else if (modifier[modifierIn + 1] == '0' || duration == 6) {
          duration -= 6;
        }
        // q8
        pitch2 = modifier[modifierIn + 2];
        if (modifier[modifierIn + 3] == 0 || pitch2 == -1)
          pitch2 = 10;

        // q10
        if (byte1 < 0) {
          sound1Num = 0;
          random2();
          sound2Stop = (0x40 >> 1) + 2;
        } else {
          // is positive
          if (byte1 == 2) {
            // 64A4
            // Make a white noise sound!
            byte volume = (duration == 6) ? 15 : 1;  // volume mask
            for (duration <<= 2; duration > 0; duration--) {
              playTone(pin, sound1Num, random2(), 8, 12, 11, volume);
              // Increase the volume
              if (++volume == 16)
                volume = 15;  // full volume from now on
            }
            continue;

          } else {
            // q11
            if (byte1)
              delay2(25);
          }
        }
      }

      // 6186
      pitch1 += defaultPitch + punctuationPitchDelta;
      if (pitch1 < 1)
        pitch1 = 1;

      pitch2 += defaultPitch + punctuationPitchDelta;
      if (pitch2 < 1)
        pitch2 = 1;

      // get next phoneme
      phoneme = phonemes[phonemeIn + 2];

      if (phoneme == 0 || phoneme == 'z') {
        if (duration == 1)
          delay2(60);
        phoneme = 'a';  // change to a pause
      } else {
        // s6
        if (byte2 != 1)
          byte2 = (byte2 + pgm_read_byte(&SoundIndex[phoneme - 'A'].byte2)) >> 1;

        if (byte1 < 0 || pgm_read_byte(&SoundIndex[phoneme - 'A'].byte1))
          phoneme = 'a';  // change to a pause
      }

      // S10
      sound2Num = pgm_read_byte(&SoundIndex[phoneme - 'A'].SoundNumber);

      sound1Duration = 0x80;  // play half of sound 1
      if (sound2Num == sound1Num)
        byte2 = duration;

      // S11
      if ((byte2 >> 1) == 0) {
        sound1Duration = 0xff;  // play all of sound 1
      } else {
        // The fade speed between the two sounds
        fadeSpeed = (sound1Duration + (byte2 >> 1)) / byte2;

        if (duration == 1) {
          sound2Stop = 0x40;      // dont play sound2
          sound1Duration = 0xff;  // play all of sound 1
          pitch1 = 12;
        }
      }

      soundPos = 0;
      do {
        byte sound1Stop = (sound1Duration >> 2) & 0x3fu;
        byte sound1End = min(sound1Stop, sound2Stop);

        if (sound1Stop)
          soundPos = playTone(pin, sound1Num, soundPos, pitch1, pitch1, sound1End, 15);

        // s18
        if (sound2Stop != 0x40) {
          soundPos = playTone(pin, sound2Num, soundPos, pitch2, pitch2, sound2Stop - sound1End, 15);
        }
        // s23
        if (sound1Duration != 0xff && duration < byte2) {
          // Fade sound1 out
          sound1Duration -= fadeSpeed;
          if (sound1Duration >= 0xC8)
            sound1Duration = 0;  // stop playing sound 1
        }
        // Call any additional sound
        if (byte1 == -1)
          play(pin, 3, 30);  // make an 'f' sound
        else if (byte1 == -2)
          play(pin, 3, 29);  // make an 's' sound
        else if (byte1 == -3)
          play(pin, 3, 33);  // make a 'th' sound
        else if (byte1 == -4)
          play(pin, 3, 27);  // make a 'sh' sound

      } while (--duration);

      // Scan ahead to find a '.' or a '?' as this will change the pitch
      punctuationPitchDelta = 0;
      for (i = 6; i > 0; i--) {
        char next = phonemes[phonemeIn + (i * 2)];
        if (next == 'i')
          // found a full stop
          punctuationPitchDelta = 6 - i;  // Lower the pitch
        else if (next == 'h')
          // found a question mark
          punctuationPitchDelta = i - 6;  // Raise the pitch
      }

      if (byte1 == 1)
        delay2(25);
    }  // next phoneme
  }
  soundOff(pin);
}

/*
 * Speak a line of text
 */
void TTS::sayText(const char* original) {
  static char text[sizeof(phonemes)];
  if (textToPhonemes(original, text))
    sayPhonemes(text);
}

// sets the region; 0 AR (Argentina y Uruguay)  1 ES (España)  2 OT (otros)
void TTS::setRegion(uint8_t region) {
  regionN = region;
}
