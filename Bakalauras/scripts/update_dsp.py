import os
import re

# --- NUSTATYMAI ---
# Pakeisk si kelią į savo tikrajį SigmaStudio sugeneruotą failą
SIGMA_EXPORT_FILE = r'C:\Users\PC\Desktop\bakalauras sigma eq\Design 1_IC_1.h'
TARGET_HEADER = r'include/main.h'

def extract_array_data(content, array_name):
    """
    Istraukia masyvo turini tarp { ir }. 
    Pritaikyta tiek ADI_REG_TYPE, tiek uint8_t formatams.
    """
    pattern = rf'{array_name}\[.*?\]\s*=\s*\{{(.*?)\}};'
    match = re.search(pattern, content, re.DOTALL)
    if match:
        return match.group(1).strip()
    return None

def update_dsp_data():
    if not os.path.exists(SIGMA_EXPORT_FILE):
        print(f"!!! KLAIDA: Nerastas SigmaStudio failas: {SIGMA_EXPORT_FILE}")
        return

    print(f"--- DSP AUTOMATIZACIJA: Nuskaitomi duomenys is {SIGMA_EXPORT_FILE} ---")
    
    # Atidarymo metu nurodome encoding='utf-8', kad isvengtume klaidu skaitant
    with open(SIGMA_EXPORT_FILE, 'r', encoding='utf-8', errors='ignore') as f:
        content = f.read()

    # Istraukiame tikruosius duomenis
    program_data = extract_array_data(content, "Program_Data_IC_1")
    param_data = extract_array_data(content, "Param_Data_IC_1")

    if not program_data or not param_data:
        print("!!! KLAIDA: Nepavyko rasti Program_Data_IC_1 arba Param_Data_IC_1!")
        return

    # Rasome galutini main.h faila naudojant UTF-8 koduote
    with open(TARGET_HEADER, 'w', encoding='utf-8') as f:
        f.write("#ifndef MAIN_H\n#define MAIN_H\n\n#include <Arduino.h>\n\n")
        
        f.write("// --- R0: Branduolio sustabdymas (Core Stop) ---\n")
        f.write("const uint8_t R0_COREREGISTER_IC_1_Default[] = {\n  0x00, 0x18\n};\n\n")
        
        f.write("// --- R3: Aparaturos (HW) konfigūracija ---\n")
        f.write("const uint8_t R3_HWCONFIGURATION_IC_1_Default[] = {\n")
        f.write("  0x00, 0x18, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, \n")
        f.write("  0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01\n")
        f.write("};\n\n")
        
        f.write("// --- R4: Branduolio paleidimas (Core Run) ---\n")
        f.write("const uint8_t R4_COREREGISTER_IC_1_Default[] = {\n  0x00, 0x1C\n};\n\n")
        
        f.write("// --- Pagrindine Programa (Istraukta automatiskai) ---\n")
        f.write(f"const uint8_t Program_Data_IC_1[] = {{\n{program_data}\n}};\n\n")
        
        f.write("// --- Parametrai (Istraukti automatiskai) ---\n")
        f.write(f"const uint8_t Param_Data_IC_1[] = {{\n{param_data}\n}};\n\n")
        
        f.write("#endif\n")

    print(f"--- DSP AUTOMATIZACIJA: {TARGET_HEADER} sekmingai atnaujintas! ---")

if __name__ == "__main__":
    update_dsp_data()