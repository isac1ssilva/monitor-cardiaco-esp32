/*
 * Sistema de Monitoramento Cardíaco de Baixo Custo (ODS 3)
 * Autores: Wagner Araujo Marcelino Junior e Isac Santana Silva
 * Disciplina: Projeto de IoT — Universidade Presbiteriana Mackenzie
 *
 * Plataforma: ESP32 DevKit V1 | Sensor: AD8232 (ECG) | Atuadores: buzzer ativo + LED
 * Comunicação: MQTT (biblioteca PubSubClient) sobre TCP/IP, broker público HiveMQ.
 *
 * Modos de operação (ver SIMULACAO_WOKWI abaixo):
 *   1 = Wokwi: o simulador não possui o AD8232, então o sinal de ECG é sintético e
 *       controlado por um potenciômetro (BPM) e duas chaves (eletrodos LO+/LO-).
 *   0 = Hardware real: lê o AD8232 em GPIO34 e os pinos LO+/LO-.
 * Todo o restante (detecção de BPM, alarme, MQTT) é idêntico nos dois modos.
 */

#include <WiFi.h>
#include <PubSubClient.h>
#include <sys/time.h>
#include <time.h>
// ---- ecg_detector.h (incorporado) ----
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

// ---- fim ecg_detector.h ----

#define SIMULACAO_WOKWI 1   // 1 = Wokwi (ECG sintético) | 0 = AD8232 real

// ---------------- Wi-Fi ----------------
#if SIMULACAO_WOKWI
const char* WIFI_SSID = "Wokwi-GUEST";   // rede virtual do Wokwi
const char* WIFI_PASS = "";
#else
const char* WIFI_SSID = "SEU_WIFI";
const char* WIFI_PASS = "SUA_SENHA";
#endif

// ---------------- MQTT ----------------
const char* MQTT_HOST = "broker.hivemq.com";   // broker público (sem autenticação)
const int   MQTT_PORT = 1883;
char MQTT_CLIENT_ID[40] = "upm-ods3-ecg-esp32";  // recebe sufixo aleatório no setup() (evita colisão no broker público)
// Prefixo único para não colidir com outros usuários do broker público:
#define BASE "upm/ods3/ecg-monitor/"
const char* T_TELEMETRIA = BASE "telemetria";  // QoS 0, 1 Hz
const char* T_EVENTO     = BASE "evento";      // retain, só em mudança de estado
const char* T_STATUS     = BASE "status";      // retain + LWT (online/offline)
const char* T_COMANDO    = BASE "comando";     // entrada (assinado)
const char* T_ACK        = BASE "ack";         // confirmação de comandos

// ---------------- Pinos ----------------
const int PIN_ECG    = 34;  // OUTPUT do AD8232 (ADC1)
const int PIN_LO_P   = 26;  // LO+
const int PIN_LO_N   = 27;  // LO-
const int PIN_BUZZER = 23;
const int PIN_LED    = 22;  // LED + resistor 220 ohm
const int PIN_BTN    = 5;   // botão físico "silenciar" (pull-up interno)
const int PIN_POT    = 35;  // só no Wokwi: potenciômetro que define o BPM simulado

// ---------------- Estado ----------------
WiFiClient espClient;
PubSubClient mqtt(espClient);
EcgDetector detector;

const uint32_t PERIODO_AMOSTRA_MS = 10;     // 100 Hz
const uint32_t PERIODO_TELEMETRIA_MS = 1000;
const uint32_t SILENCIO_MS = 30000;         // duração do "silenciar"
const int N_AMOSTRAS_PUB = 25;              // 25 pontos de ECG por pacote (a cada 4ª amostra)

int  amostrasEcg[N_AMOSTRAS_PUB];
int  nAmostras = 0, contDecimacao = 0;
int  ultimoAdc = 0;
bool eletrodoSolto = false;
EstadoRitmo estadoAtual = RITMO_SEM_SINAL;
EstadoRitmo estadoPublicado = RITMO_NORMAL;
bool soltoPublicado = false;
uint32_t silencioAte = 0;
int  forcaBuzzer = -1, forcaLed = -1;       // -1 automático, 0 desliga, 1 liga (comandos)
uint32_t tAmostra = 0, tTelemetria = 0;
float faseSim = 0;

// ---------------- Utilidades ----------------
int64_t epochMs() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (int64_t)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

void publicarAck(const char* cmd) {
    char buf[120];
    snprintf(buf, sizeof(buf), "{\"cmd\":\"%s\",\"ts_ms\":%lld}", cmd, (long long)epochMs());
    mqtt.publish(T_ACK, buf);
}

// ---------------- Atuadores ----------------
bool alarmeNecessario() {
    return eletrodoSolto || estadoAtual == RITMO_TAQUICARDIA || estadoAtual == RITMO_BRADICARDIA;
}

void atualizarAtuadores() {
    bool silenciado = (int32_t)(silencioAte - millis()) > 0;
    bool auto_ = alarmeNecessario() && !silenciado;
    bool buzzer = (forcaBuzzer >= 0) ? forcaBuzzer == 1 : auto_;
    bool led    = (forcaLed    >= 0) ? forcaLed    == 1 : alarmeNecessario();  // LED fica aceso mesmo silenciado
    digitalWrite(PIN_BUZZER, buzzer ? HIGH : LOW);
    digitalWrite(PIN_LED, led ? HIGH : LOW);
}

// ---------------- MQTT ----------------
void aoReceberMensagem(char* topic, byte* payload, unsigned int len) {
    String msg;
    for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];
    msg.trim();
    Serial.printf("[MQTT] comando recebido: %s\n", msg.c_str());

    if      (msg == "silenciar")  { silencioAte = millis() + SILENCIO_MS; }
    else if (msg == "auto")       { forcaBuzzer = -1; forcaLed = -1; silencioAte = 0; }
    else if (msg == "buzzer_on")  { forcaBuzzer = 1; }
    else if (msg == "buzzer_off") { forcaBuzzer = 0; }
    else if (msg == "led_on")     { forcaLed = 1; }
    else if (msg == "led_off")    { forcaLed = 0; }
    else if (msg == "ping")       { /* só confirma */ }
    else return;

    atualizarAtuadores();      // age primeiro...
    publicarAck(msg.c_str());  // ...e só então confirma, com o instante da ação
}

bool conectarMqtt() {
    if (mqtt.connected()) return true;
    static uint32_t ultimaTentativa = 0;
    if (millis() - ultimaTentativa < 3000 && ultimaTentativa != 0) return false;
    ultimaTentativa = millis();
    Serial.print("[MQTT] conectando ao broker... ");
    // LWT: se o ESP32 cair, o broker publica "offline" (retain, QoS 1)
    if (mqtt.connect(MQTT_CLIENT_ID, nullptr, nullptr, T_STATUS, 1, true, "offline")) {
        Serial.println("ok");
        mqtt.publish(T_STATUS, "online", true);
        mqtt.subscribe(T_COMANDO, 1);
        return true;
    }
    Serial.printf("falhou (rc=%d)\n", mqtt.state());
    return false;
}

void publicarEvento(const char* alerta, int bpm) {
    char buf[200];
    snprintf(buf, sizeof(buf),
             "{\"device_id\":\"esp32-ecg\",\"alerta\":\"%s\",\"bpm\":%d,\"lead_ok\":%s,\"ts_ms\":%lld}",
             alerta, bpm, eletrodoSolto ? "false" : "true", (long long)epochMs());
    mqtt.publish(T_EVENTO, buf, true);   // retain
    Serial.printf("[EVENTO] %s\n", buf);
}

void publicarTelemetria() {
    char buf[700];
    int n = snprintf(buf, sizeof(buf),
        "{\"device_id\":\"esp32-ecg\",\"bpm\":%d,\"adc\":%d,\"lead_ok\":%s,\"estado\":\"%s\","
        "\"alarme\":%s,\"ts_ms\":%lld,\"ecg\":[",
        detector.bpm(), ultimoAdc, eletrodoSolto ? "false" : "true",
        eletrodoSolto ? "eletrodo_solto" : EcgDetector::nomeEstado(estadoAtual),
        alarmeNecessario() ? "true" : "false", (long long)epochMs());
    for (int i = 0; i < nAmostras && n < (int)sizeof(buf) - 12; i++)
        n += snprintf(buf + n, sizeof(buf) - n, "%s%d", i ? "," : "", amostrasEcg[i]);
    snprintf(buf + n, sizeof(buf) - n, "]}");
    mqtt.publish(T_TELEMETRIA, buf);
    nAmostras = 0;
}

// ---------------- Aquisição ----------------
#if SIMULACAO_WOKWI
float gauss(float x, float c, float w, float a) { float d = (x - c) / w; return a * expf(-d * d); }

// ECG sintético (P, QRS, T) — mesmo modelo testado em tools/test_detector.cpp
int lerEcg() {
    int pot = analogRead(PIN_POT);
    float bpmSim = 30.0f + 120.0f * pot / 4095.0f;   // 30..150 bpm (meio ≈ 90)
    faseSim += (PERIODO_AMOSTRA_MS / 1000.0f) * bpmSim / 60.0f;
    if (faseSim >= 1.0f) faseSim -= 1.0f;
    float v = gauss(faseSim, 0.18f, 0.035f, 0.12f) - gauss(faseSim, 0.285f, 0.010f, 0.12f)
            + gauss(faseSim, 0.30f, 0.012f, 1.00f) - gauss(faseSim, 0.318f, 0.012f, 0.25f)
            + gauss(faseSim, 0.55f, 0.055f, 0.30f);
    return (int)(1800 + 1700 * v) + (int)random(-30, 30);
}
bool lerEletrodoSolto() {   // chaves ligadas a 3V3: HIGH = eletrodo solto
    return digitalRead(PIN_LO_P) == HIGH || digitalRead(PIN_LO_N) == HIGH;
}
#else
int lerEcg() { return analogRead(PIN_ECG); }
bool lerEletrodoSolto() {
    return digitalRead(PIN_LO_P) == HIGH || digitalRead(PIN_LO_N) == HIGH;  // AD8232: HIGH = solto
}
#endif

// ---------------- Setup / Loop ----------------
void setup() {
    Serial.begin(115200);
    pinMode(PIN_LO_P, INPUT_PULLDOWN);
    pinMode(PIN_LO_N, INPUT_PULLDOWN);
    pinMode(PIN_BUZZER, OUTPUT);
    pinMode(PIN_LED, OUTPUT);
    pinMode(PIN_BTN, INPUT_PULLUP);
    digitalWrite(PIN_BUZZER, LOW);
    digitalWrite(PIN_LED, LOW);

    Serial.println("\n=== Monitor Cardiaco IoT (ESP32 + AD8232 + MQTT) ===");
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.print("Conectando ao Wi-Fi");
    while (WiFi.status() != WL_CONNECTED) { delay(250); Serial.print("."); }
    Serial.printf("\nWi-Fi conectado. IP: %s\n", WiFi.localIP().toString().c_str());

    configTime(0, 0, "pool.ntp.org", "time.google.com");   // relógio para os timestamps (ms)
    Serial.print("Sincronizando relogio (NTP)");
    for (int i = 0; i < 40 && time(nullptr) < 1700000000; i++) { delay(250); Serial.print("."); }
    Serial.println(time(nullptr) > 1700000000 ? " ok" : " falhou (timestamps imprecisos)");

    snprintf(MQTT_CLIENT_ID, sizeof(MQTT_CLIENT_ID), "upm-ods3-ecg-%04x%04x", (unsigned)random(0x10000), (unsigned)random(0x10000));
    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(aoReceberMensagem);
    mqtt.setBufferSize(1024);
}

void loop() {
    if (conectarMqtt()) mqtt.loop();

    uint32_t agora = millis();

    // Botão físico: silencia o buzzer por 30 s
    if (digitalRead(PIN_BTN) == LOW) { silencioAte = agora + SILENCIO_MS; delay(50); }

    // Aquisição a 100 Hz
    if (agora - tAmostra >= PERIODO_AMOSTRA_MS) {
        tAmostra = agora;
        ultimoAdc = lerEcg();
        eletrodoSolto = lerEletrodoSolto();
        if (eletrodoSolto) {
            detector.reset();
        } else {
            detector.update(ultimoAdc, agora);
        }
        estadoAtual = eletrodoSolto ? RITMO_SEM_SINAL : detector.estado();

        if (++contDecimacao >= 4) {                 // guarda 1 a cada 4 amostras (25 Hz)
            contDecimacao = 0;
            if (nAmostras < N_AMOSTRAS_PUB) amostrasEcg[nAmostras++] = ultimoAdc;
        }

        atualizarAtuadores();

        // Eventos só quando o estado muda (o instante da detecção vai em ts_ms)
        if (mqtt.connected()) {
            if (eletrodoSolto != soltoPublicado) {
                soltoPublicado = eletrodoSolto;
                publicarEvento(eletrodoSolto ? "eletrodo_desconectado" : "eletrodo_reconectado", detector.bpm());
            } else if (!eletrodoSolto && estadoAtual != estadoPublicado && estadoAtual != RITMO_SEM_SINAL) {
                estadoPublicado = estadoAtual;
                publicarEvento(estadoAtual == RITMO_NORMAL ? "normalizado" : EcgDetector::nomeEstado(estadoAtual),
                               detector.bpm());
            }
        }
    }

    // Telemetria a 1 Hz
    if (mqtt.connected() && agora - tTelemetria >= PERIODO_TELEMETRIA_MS) {
        tTelemetria = agora;
        publicarTelemetria();
        Serial.printf("BPM=%d estado=%s adc=%d lead=%s\n", detector.bpm(),
                      EcgDetector::nomeEstado(estadoAtual), ultimoAdc, eletrodoSolto ? "SOLTO" : "ok");
    }
}
