// Teste do detector de BPM no computador (sem ESP32).
// Compilar e executar:  g++ -std=c++11 -I../firmware/monitor_cardiaco test_detector.cpp -o test_detector && ./test_detector
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include "ecg_detector.h"

// Mesmo gerador de ECG sintético usado no firmware (modo Wokwi).
static float g(float x, float c, float w, float a) { float d = (x - c) / w; return a * expf(-d * d); }
static int ecgSintetico(float fase) {
    float v = g(fase, 0.18f, 0.035f, 0.12f)    // onda P
            - g(fase, 0.285f, 0.010f, 0.12f)   // Q
            + g(fase, 0.30f, 0.012f, 1.00f)    // R
            - g(fase, 0.318f, 0.012f, 0.25f)   // S
            + g(fase, 0.55f, 0.055f, 0.30f);   // T
    return (int)(1800 + 1700 * v);
}

static int rodar(float bpmReal, int segundos, float ruido) {
    EcgDetector det;
    float fase = 0;
    uint32_t t = 0;
    for (int i = 0; i < segundos * 100; i++) {
        fase += 0.01f * bpmReal / 60.0f;
        if (fase >= 1) fase -= 1;
        int adc = ecgSintetico(fase) + (int)((rand() % 2001 - 1000) / 1000.0f * ruido);
        det.update(adc, t);
        t += 10;
    }
    return det.bpm();
}

int main() {
    int falhas = 0;
    float casos[] = {30, 35, 40, 45, 60, 75, 90, 100, 110, 130, 160};
    for (float b : casos) {
        int lido = rodar(b, 20, 40.0f);
        bool ok = std::abs(lido - (int)b) <= 3;
        printf("BPM real %5.0f -> detectado %3d  %s\n", b, lido, ok ? "OK" : "FALHA");
        if (!ok) falhas++;
    }
    // Sem sinal (linha reta) deve resultar em BPM 0
    EcgDetector det; for (int i = 0; i < 1500; i++) det.update(2000, i * 10);
    printf("Linha reta -> BPM %d %s\n", det.bpm(), det.bpm() == 0 ? "OK" : "FALHA");
    if (det.bpm() != 0) falhas++;
    printf(falhas ? "\n%d FALHA(S)\n" : "\nTodos os testes passaram\n", falhas);
    return falhas ? 1 : 0;
}
