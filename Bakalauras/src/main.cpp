#include <Arduino.h>
#include <Wire.h>
#include <math.h> 
#include "BluetoothSerial.h"
#include "main.h" 
#include <Preferences.h>

#define DSP_I2C_ADDRESS 0x34 
const int ledPin = 2; 

BluetoothSerial SerialBT;
Preferences preferences;

// Maksimalus juostų skaičius pagal tavo naujausią .h failą
#define MAX_AMP_BANDS 10
#define MAX_RCA_BANDS 10
#define MAX_SUB_BANDS 6  

struct EQSettings {
  float f;
  float g;
  float q;
  bool set;
};

EQSettings ampEQ[MAX_AMP_BANDS];
EQSettings rcaEQ[MAX_RCA_BANDS];
EQSettings subEQ[MAX_SUB_BANDS];

float current_v_amp = 1.0f;
float current_v_rca = 1.0f;
int current_s_mode = 0;
int current_s_bass = 0;

unsigned long lastCommandTime = 0;
bool savePending = false;

// ==========================================================
// 1. ŽEMO LYGIO DSP KOMUNIKACIJA (Turi būti viršuje!)
// ==========================================================

void writeDSP(uint16_t regAddress, const uint8_t *data, uint16_t length) {
  uint16_t bytesSent = 0;
  uint8_t wordSize = 1;   
  uint8_t maxChunk = 30;  

  if (regAddress == 0x0400) { wordSize = 5; maxChunk = 30; }
  else if (regAddress == 0x0000) { wordSize = 4; maxChunk = 28; }
  else if (regAddress >= 0x0800) { wordSize = 2; maxChunk = 30; }

  while (bytesSent < length) {
    uint16_t currentChunkSize = length - bytesSent;
    if (currentChunkSize > maxChunk) currentChunkSize = maxChunk;

    Wire.beginTransmission(DSP_I2C_ADDRESS);
    uint16_t currentAddress = regAddress + (bytesSent / wordSize); 
    Wire.write(currentAddress >> 8);   
    Wire.write(currentAddress & 0xFF); 
    
    for (uint16_t i = 0; i < currentChunkSize; i++) {
      Wire.write(data[bytesSent + i]);
    }
    
    Wire.endTransmission();
    bytesSent += currentChunkSize;
    delay(2); 
  }
}

void writeAdau32(uint16_t regAddress, int32_t data32) {
  Wire.beginTransmission(DSP_I2C_ADDRESS);
  Wire.write(regAddress >> 8);
  Wire.write(regAddress & 0xFF);
  Wire.write((data32 >> 24) & 0xFF);
  Wire.write((data32 >> 16) & 0xFF);
  Wire.write((data32 >> 8) & 0xFF);
  Wire.write(data32 & 0xFF);
  Wire.endTransmission();
}

void writeAdau16(uint16_t regAddress, uint16_t data16) {
  Wire.beginTransmission(DSP_I2C_ADDRESS);
  Wire.write(regAddress >> 8);
  Wire.write(regAddress & 0xFF);
  Wire.write((data16 >> 8) & 0xFF);
  Wire.write(data16 & 0xFF);
  Wire.endTransmission();
}

void safeloadBiquad(uint16_t targetBaseAddress, float b0, float b1, float b2, float a1, float a2) {
  int32_t coeffs[5] = {
    (int32_t)(b0 * 8388608.0f), 
    (int32_t)(b1 * 8388608.0f),
    (int32_t)(b2 * 8388608.0f), 
    (int32_t)(a1 * 8388608.0f),
    (int32_t)(a2 * 8388608.0f)
  };

  // 1. Surasome duomenis i Safeload Data (0x0810 - 0x0814) vienu I2C paketu
  Wire.beginTransmission(DSP_I2C_ADDRESS);
  Wire.write(0x08); 
  Wire.write(0x10); 
  for (int i = 0; i < 5; i++) {
    Wire.write(0x00); // 5.23 format reikalauja 1 baito padding
    Wire.write((coeffs[i] >> 24) & 0xFF);
    Wire.write((coeffs[i] >> 16) & 0xFF);
    Wire.write((coeffs[i] >> 8) & 0xFF);
    Wire.write(coeffs[i] & 0xFF);
  }
  Wire.endTransmission();

  // 2. Surasome tikslinius adresus i Safeload Address (0x0815 - 0x0819) vienu I2C paketu
  Wire.beginTransmission(DSP_I2C_ADDRESS);
  Wire.write(0x08); 
  Wire.write(0x15); 
  for (int i = 0; i < 5; i++) {
    uint16_t addr = targetBaseAddress + i;
    Wire.write((addr >> 8) & 0xFF);
    Wire.write(addr & 0xFF);
  }
  Wire.endTransmission();

  // 3. Aktyvuojame Safeload per Core Control (0x081C)
  // Reikia uztikrinti, kad nepakeistume kitu Core registru bitu
  writeAdau16(0x081C, 0x003C); 
  delayMicroseconds(500); // Leidziame DSP suvirskinti pakeitimus
}

void setParametricEQ(uint16_t addr, float f, float g, float q) {
  // Griežtos ribos, kad DSP "neužkabintų"
  if (q < 0.1f) q = 0.1f;
  if (f < 20.0f) f = 20.0f;
  if (g < -20.0f) g = -20.0f;
  if (g > 20.0f) g = 20.0f;

  // Iš anksto suskaičiuota konstanta: 2.0f * M_PI / 48000.0f
  const float W0_FACTOR = 0.00013089969f; 
  
  float A = pow(10.0f, g / 40.0f);
  float w0 = W0_FACTOR * f;
  float cos_w0 = cos(w0);
  float alpha = sin(w0) / (2.0f * q);

  // Robert Bristow-Johnson Peaking EQ formulės
  float b0 = 1.0f + alpha * A;
  float b1 = -2.0f * cos_w0;
  float b2 = 1.0f - alpha * A;
  float a0 = 1.0f + alpha / A;
  float a1 = -2.0f * cos_w0;
  float a2 = 1.0f - alpha / A;

  // Normalizacija ir ADAU inversija (SVARBU!). Naudojame daugybą vietoje dalybos didesniam greičiui.
  float a0_inv = 1.0f / a0;
  b0 *= a0_inv;
  b1 *= a0_inv;
  b2 *= a0_inv;
  a1 = -(a1 * a0_inv); // Invertuojame a1
  a2 = -(a2 * a0_inv); // Invertuojame a2

  safeloadBiquad(addr, b0, b1, b2, a1, a2);
}

void setVolume(uint16_t addr, float vol) {
  writeAdau32(addr, (int32_t)(vol * 8388608.0f));
}

void setSwitch(uint16_t addr, int state) {
  writeAdau32(addr, (int32_t)state);
}

// ==========================================================
// 2. SETUP
// ==========================================================
void setup() {
  pinMode(ledPin, OUTPUT);
  Serial.begin(115200);
  Wire.begin(21, 22);
  Wire.setClock(400000); 

  // ADAU1701 Boot seka - Dabar writeDSP jau žinomas!
  writeDSP(0x081C, R0_COREREGISTER_IC_1_Default, sizeof(R0_COREREGISTER_IC_1_Default));
  writeDSP(0x0400, Program_Data_IC_1, sizeof(Program_Data_IC_1));
  writeDSP(0x0000, Param_Data_IC_1, sizeof(Param_Data_IC_1));
  writeDSP(0x0800, R3_HWCONFIGURATION_IC_1_Default, sizeof(R3_HWCONFIGURATION_IC_1_Default));
  writeDSP(0x081C, R4_COREREGISTER_IC_1_Default, sizeof(R4_COREREGISTER_IC_1_Default));

  preferences.begin("dsp_app", false);
  current_v_amp = preferences.getFloat("v_amp", 1.0f);
  current_v_rca = preferences.getFloat("v_rca", 1.0f);
  current_s_mode = preferences.getInt("s_mode", 0);
  current_s_bass = preferences.getInt("s_bass", 0);
  preferences.getBytes("ampEQ", ampEQ, sizeof(ampEQ));
  preferences.getBytes("rcaEQ", rcaEQ, sizeof(rcaEQ));
  preferences.getBytes("subEQ", subEQ, sizeof(subEQ));

  setVolume(2, current_v_amp); setVolume(4, current_v_amp);
  setVolume(3, current_v_rca); setVolume(5, current_v_rca);
  setSwitch(192, current_s_mode);
  setSwitch(191, current_s_bass);

  for (int i = 0; i < MAX_AMP_BANDS; i++) if(ampEQ[i].set) setParametricEQ(6 + (i*5), ampEQ[i].f, ampEQ[i].g, ampEQ[i].q);
  for (int i = 0; i < MAX_RCA_BANDS; i++) if(rcaEQ[i].set) setParametricEQ(56 + (i*5), rcaEQ[i].f, rcaEQ[i].g, rcaEQ[i].q);
  for (int i = 0; i < MAX_SUB_BANDS; i++) if(subEQ[i].set) setParametricEQ(121 + (i*5), subEQ[i].f, subEQ[i].g, subEQ[i].q);

  SerialBT.begin("Mano_DSP_Stiprintuvas");
  digitalWrite(ledPin, HIGH);
}

// ==========================================================
// 3. LOOP
// ==========================================================
void loop() {
  while (SerialBT.available()) {
    String command = SerialBT.readStringUntil('\n');
    command.trim();
    if (command.length() == 0) continue;

    savePending = true;
    lastCommandTime = millis();
    const char* cmdStr = command.c_str();

    if (command.startsWith("V_AMP:")) {
      current_v_amp = atof(cmdStr + 6);
      setVolume(2, current_v_amp); setVolume(4, current_v_amp);
    } 
    else if (command.startsWith("V_RCA:")) {
      current_v_rca = atof(cmdStr + 6);
      setVolume(3, current_v_rca); setVolume(5, current_v_rca);
    } 
    else if (command.startsWith("S_MODE:")) {
      current_s_mode = atoi(cmdStr + 7);
      setSwitch(192, current_s_mode);
    } 
    else if (command.startsWith("S_BASS:")) {
      current_s_bass = atoi(cmdStr + 7);
      setSwitch(191, current_s_bass);
    } 
    else if (command.startsWith("E_")) {
      char target[10]; int band; float f, g, q;
      if (sscanf(cmdStr, "%9[^:]:%d:%f:%f:%f", target, &band, &f, &g, &q) == 5) {
        uint16_t addr = 0;
        if (strcmp(target, "E_AMP") == 0 && band < MAX_AMP_BANDS) {
          addr = 6 + (band * 5);
          ampEQ[band] = {f, g, q, true};
        } 
        else if (strcmp(target, "E_RCA") == 0 && band < MAX_RCA_BANDS) {
          addr = 56 + (band * 5);
          rcaEQ[band] = {f, g, q, true};
        } 
        else if (strcmp(target, "E_SUB") == 0 && band < MAX_SUB_BANDS) {
          addr = 121 + (band * 5); 
          subEQ[band] = {f, g, q, true};
        }

        if (addr > 0) {
          setParametricEQ(addr, f, g, q);
          Serial.printf("BT: %s ch %d at addr %d\n", target, band, addr);
        }
      }
    }
  }

  if (savePending && (millis() - lastCommandTime > 2000)) {
    preferences.putFloat("v_amp", current_v_amp);
    preferences.putFloat("v_rca", current_v_rca);
    preferences.putInt("s_mode", current_s_mode);
    preferences.putInt("s_bass", current_s_bass);
    preferences.putBytes("ampEQ", ampEQ, sizeof(ampEQ));
    preferences.putBytes("rcaEQ", rcaEQ, sizeof(rcaEQ));
    preferences.putBytes("subEQ", subEQ, sizeof(subEQ));
    savePending = false;
    Serial.println("Nustatymai isaugoti!");
  }
}