/*
 * ecg_detector.h — Detecção de batimentos (picos R) e classificação do ritmo.
 *
 * Header-only e sem dependência do Arduino, para poder ser testado no
 * computador (ver tools/test_detector.cpp). Chamar update() a cada amostra
 * (100 Hz) com o valor bruto do ADC (0–4095) e o instante em milissegundos.
 *
 * Algoritmo:
 *   1. baseline = média móvel exponencial do sinal;
 *   2. pico    = máximo recente, decaindo lentamente em direção ao baseline;
 *   3. limiar  = baseline + 0,55 * (pico - baseline);
 *   4. Um batimento é registrado na subida do sinal acima do limiar, respeitando
 *      período refratário de 300 ms;
 *   5. BPM = 60000 / média dos últimos 4 intervalos RR.
 */
#ifndef ECG_DETECTOR_H
#define ECG_DETECTOR_H

#include <stdint.h>

enum EstadoRitmo { RITMO_SEM_SINAL = 0, RITMO_NORMAL, RITMO_TAQUICARDIA, RITMO_BRADICARDIA };

static const int   BPM_LIMITE_TAQUICARDIA = 100;  // acima disso: taquicardia
static const int   BPM_LIMITE_BRADICARDIA = 50;   // abaixo disso: bradicardia
static const uint32_t REFRATARIO_MS       = 300;  // intervalo mínimo entre batimentos
static const uint32_t TIMEOUT_SEM_BATIDA  = 4000; // sem batimento por 4 s => sem sinal

class EcgDetector {
public:
    EcgDetector() { reset(); }

    void reset() {
        baseline_ = 2048.0f;
        pico_ = 2048.0f;
        acima_ = false;
        ultimoR_ = 0;
        nRR_ = 0;
        idxRR_ = 0;
        bpm_ = 0;
        batimento_ = false;
        iniciado_ = false;
        ultimoValido_ = false;
    }

    // Retorna true quando um novo batimento (pico R) foi detectado nesta amostra.
    bool update(int adc, uint32_t agora_ms) {
        float x = (float)adc;
        if (!iniciado_) { baseline_ = x; pico_ = x; iniciado_ = true; ultimoR_ = agora_ms; }

        baseline_ += 0.01f * (x - baseline_);
        if (x > pico_) pico_ = x;
        else pico_ -= 0.003f * (pico_ - baseline_);

        float amplitude = pico_ - baseline_;
        batimento_ = false;

        if (amplitude > 150.0f) {  // ignora ruído quando não há sinal
            float limiar = baseline_ + 0.55f * amplitude;
            if (!acima_ && x > limiar && (agora_ms - ultimoR_) > REFRATARIO_MS) {
                acima_ = true;
                if (nRR_ > 0 || ultimoR_ != 0) {
                    uint32_t rr = agora_ms - ultimoR_;
                    if (rr >= REFRATARIO_MS && rr < 2500 && ultimoValido_) {
                        rr_[idxRR_] = rr;
                        idxRR_ = (idxRR_ + 1) % 4;
                        if (nRR_ < 4) nRR_++;
                        uint32_t soma = 0;
                        for (int i = 0; i < nRR_; i++) soma += rr_[i];
                        bpm_ = (int)(60000.0f * nRR_ / soma + 0.5f);
                    }
                }
                ultimoR_ = agora_ms;
                ultimoValido_ = true;
                batimento_ = true;
            } else if (acima_ && x < baseline_ + 0.30f * amplitude) {
                acima_ = false;
            }
        }

        if ((agora_ms - ultimoR_) > TIMEOUT_SEM_BATIDA) {  // perdeu o sinal
            bpm_ = 0;
            nRR_ = 0;
            ultimoValido_ = false;
        }
        return batimento_;
    }

    int bpm() const { return bpm_; }

    EstadoRitmo estado() const {
        if (bpm_ <= 0) return RITMO_SEM_SINAL;
        if (bpm_ > BPM_LIMITE_TAQUICARDIA) return RITMO_TAQUICARDIA;
        if (bpm_ < BPM_LIMITE_BRADICARDIA) return RITMO_BRADICARDIA;
        return RITMO_NORMAL;
    }

    static const char* nomeEstado(EstadoRitmo e) {
        switch (e) {
            case RITMO_NORMAL:      return "normal";
            case RITMO_TAQUICARDIA: return "taquicardia";
            case RITMO_BRADICARDIA: return "bradicardia";
            default:                return "sem_sinal";
        }
    }

private:
    float baseline_, pico_;
    bool acima_, batimento_, iniciado_;
    bool ultimoValido_ = false;
    uint32_t ultimoR_;
    uint32_t rr_[4];
    int nRR_, idxRR_, bpm_;
};

#endif
