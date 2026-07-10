// Andrzej Kalinowski 2026
// 4x4x4 LED Cube firmware
// N-mosfet transistors for layers
// LEDs driven directly from GPIO pins
// Serial port for communication with the configuration web interface
// The offline webinterface is "hosted" on mass storage USB, using FatFSUSB

#include <Arduino.h>

#define CUBE_SIZE 4

#define TESTSEQUENCE 0
#define CHECKPINS 0

// Pin defines
// LEDs pins
const uint8_t LEDs[CUBE_SIZE][CUBE_SIZE] = {
  { 17, 18, 22, 26 },
  { 16, 19, 20, 21 },
  { 11, 12, 14, 9 },
  { 10, 15, 13, 8 }
};
// Layers pins
const uint8_t LAYERS[CUBE_SIZE] = { 2, 3, 4, 5 }; // Layers are active low

// Cube state
bool cubeState[CUBE_SIZE][CUBE_SIZE][CUBE_SIZE] = { false };

void setup() {
  Serial.begin(115200);
  
  // Initialize pins
  for(int i = 0 ; i < CUBE_SIZE; i++) {
    pinMode(LAYERS[i], OUTPUT_8MA);
    digitalWrite(LAYERS[i], HIGH); // Layers are active low
    for(int j = 0 ; j < CUBE_SIZE; j++) {
      pinMode(LEDs[i][j], OUTPUT_8MA);
      digitalWrite(LEDs[i][j], LOW);
    }
  }
}

void loop() {

  // Testing stuff: 
#ifdef TESTSEQUENCE
  // Test sequence: light up each LED in the cube one by one
  for(int i = 6 ; i < 40; i++) {
    Serial.print(i);
    digitalWrite(i, HIGH);
    delay(5000);
    digitalWrite(i, LOW);
    delay(5000);
    Serial.print("Pin ");
  }
#endif
#ifdef CHECKPINS
  // Checking pins 
  for(int i = 0 ; i < CUBE_SIZE; i++) {
    for(int j = 0 ; j < CUBE_SIZE; j++) {
      digitalWrite(LEDs[i][j], HIGH);
      delay(100);
      digitalWrite(LEDs[i][j], LOW);
    }
  }
#endif

  // Main multiplexing loop
#if !TESTSEQUENCE && !CHECKPINS
  for(int k = 0 ; k < CUBE_SIZE; k++) {
    digitalWrite(LAYERS[k], LOW);
    for(int i = 0 ; i < CUBE_SIZE; i++) {
      for(int j = 0 ; j < CUBE_SIZE; j++) {
        digitalWrite(LEDs[i][j], cubeState[i][j][k]);
        delayMicroseconds(10);
        digitalWrite(LEDs[i][j], LOW);
      }
    }
    digitalWrite(LAYERS[k], HIGH);
  }
#endif
}

void loop1() {
  for(int i = 0 ; i < CUBE_SIZE; i++) {
    for(int j = 0 ; j < CUBE_SIZE; j++) {
      for(int k = 0 ; k < CUBE_SIZE; k++) {
        cubeState[i][j][k] = !cubeState[i][j][k];
        delay(100);
      }
    }
  }
}