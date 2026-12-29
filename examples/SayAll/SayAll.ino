#include "TTS.h"
TTS tts(10);
#include "lector.h"

// Initial setup
void setup() {
  Serial.begin(115200);
}
// Main loop
void loop() {
  if (Serial.available() > 0) {
    String texto = Serial.readString();
    decirTextoYNumeros(texto);
  }
}
