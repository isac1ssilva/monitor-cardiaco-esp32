# Sistema de Monitoramento Cardíaco de Baixo Custo (ESP32 + AD8232 + MQTT)

Projeto de IoT – Universidade Presbiteriana Mackenzie – ODS 3 (Saúde e Bem-Estar).

**Autores:** Wagner Araujo Marcelino Junior (RA 10440125), Isac Santana Silva (RA 10728263).

**Vídeo (YouTube, não listado):** https://www.youtube.com/watch?v=[ID-DO-VIDEO]

## O que o projeto faz
Um ESP32 lê o sinal de ECG de um sensor AD8232, detecta os picos R, calcula a frequência cardíaca (BPM) e classifica o ritmo
(normal, taquicardia > 100 bpm, bradicardia < 50 bpm ou eletrodo solto). Em caso de anomalia aciona um **buzzer** e um **LED**.
Telemetria, eventos e status são publicados por **MQTT (TCP/IP)** no broker público HiveMQ; um painel web assina os tópicos,
mostra o ECG e envia comandos aos atuadores. (Blynk não é usado.)

![Arquitetura](docs/imagens/arquitetura.png)

## Estrutura
| Pasta | Conteúdo |
|---|---|
| `firmware/monitor_cardiaco/` | Firmware do ESP32 (`.ino` + `ecg_detector.h`) |
| `wokwi/` | Projeto do simulador Wokwi (`sketch.ino`, `diagram.json`, `libraries.txt`) |
| `dashboard/` | Painel web (HTML + mqtt.js), assina os tópicos e envia comandos |
| `tools/` | Medição de latência, emulador do ESP32, teste do detector |
| `docs/imagens/` | Figuras: arquitetura, esquema de montagem e fluxograma |
| `medicoes.*` | Resultado da medição de latência (JSON, CSV e gráfico) |

![Montagem](docs/imagens/montagem.png)

![Fluxograma](docs/imagens/fluxograma.png)

## Hardware
| Componente | Pino do ESP32 |
|---|---|
| AD8232 OUTPUT | GPIO34 (ADC) |
| AD8232 LO+ / LO− | GPIO26 / GPIO27 |
| Buzzer | GPIO23 |
| LED (+ resistor 220 Ω) | GPIO22 |
| Botão silenciar | GPIO5 |
| Wokwi: potenciômetro (simula o BPM) | GPIO35 |

No Wokwi o AD8232 é substituído por um potenciômetro (30–150 bpm) e duas chaves deslizantes (eletrodo solto).
Para o hardware real, em `monitor_cardiaco.ino` use `#define SIMULACAO_WOKWI 0` e preencha `WIFI_SSID`/`WIFI_PASS`
(Arduino IDE: placa “ESP32 Dev Module”, biblioteca PubSubClient).

## Início rápido (Wokwi)
1. Em https://wokwi.com crie um projeto ESP32 e cole o conteúdo de `wokwi/sketch.ino`, `wokwi/diagram.json` e `wokwi/libraries.txt` (PubSubClient).
2. Clique em Start. O ESP32 conecta na rede virtual `Wokwi-GUEST` e no broker `broker.hivemq.com:1883`. Mantenha a aba do Wokwi em primeiro plano.
3. Painel web (requer Python 3): `cd dashboard`, `python -m http.server 8765` e abra http://localhost:8765.
   Alternativa: assinar `upm/ods3/ecg-monitor/#` no cliente web do HiveMQ (https://www.hivemq.com/demos/websocket-client/).
4. Potenciômetro = BPM; chaves = eletrodo solto; botão verde = silenciar alarme.

## Protocolo MQTT
Broker `broker.hivemq.com`: porta 1883 (TCP) para o ESP32 e 8884 (WSS) para o painel. Prefixo: `upm/ods3/ecg-monitor/`.

| Tópico | Sentido | Conteúdo | Observação |
|---|---|---|---|
| `telemetria` | ESP32 → broker | BPM, estado e amostra do ECG, 1 Hz | QoS 0 |
| `evento` | ESP32 → broker | `taquicardia`, `bradicardia`, `eletrodo_desconectado`, `eletrodo_reconectado` (com `ts_ms`) | retain, só em mudança de estado |
| `status` | ESP32 → broker | `online` / `offline` | retain + Last Will (QoS 1) |
| `comando` | painel → ESP32 | `silenciar`, `auto`, `buzzer_on/off`, `led_on/off`, `ping` | assinatura QoS 1 |
| `ack` | ESP32 → painel | confirmação do comando, com `ts_ms` da ação | QoS 0 |

Classificação: BPM < 50 bradicardia, 50–100 normal, > 100 taquicardia (média dos últimos 4 intervalos R-R, refratário de 300 ms).

## Medição de latência
`tools/medir_latencia.py` faz 4 medições por sensor e por atuador (use `--calibrar` no Wokwi) e grava `medicoes.json/.csv/.png`.
Instalação: `pip install -r tools/requirements.txt`; execução: `cd tools && python medir_latencia.py --calibrar`.

| Item | Média (ms) |
|---|---|
| Sensor (AD8232) | 324,2 |
| Atuador buzzer | 405,0 |
| Atuador LED | 316,4 |

Medido no simulador Wokwi, com o desvio do relógio do ESP32 corrigido por pings: tratar como ordem de grandeza.

## Aviso
Protótipo acadêmico. Não é um dispositivo médico e não deve ser usado para diagnóstico.

## Licença
MIT (ver `LICENSE`).
