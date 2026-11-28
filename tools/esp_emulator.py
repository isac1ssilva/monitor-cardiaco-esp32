#!/usr/bin/env python3
"""Emulador do firmware do ESP32 (mesmo protocolo MQTT do monitor_cardiaco.ino).

Serve para (1) testar o painel e os scripts sem hardware e (2) ensaiar o vídeo.
NÃO substitui o Wokwi/ESP32 nas medições do artigo.

Uso:
  python esp_emulator.py                         # broker.hivemq.com:1883
  python esp_emulator.py --host localhost --port 1883 --bpm 75
Comandos no terminal enquanto roda:  bpm 130 | solto | conectar | sair
"""
import argparse, json, math, random, sys, threading, time
import paho.mqtt.client as mqtt

p = argparse.ArgumentParser()
p.add_argument("--host", default="broker.hivemq.com")
p.add_argument("--port", type=int, default=1883)
p.add_argument("--base", default="upm/ods3/ecg-monitor/")
p.add_argument("--bpm", type=float, default=75)
a = p.parse_args()

T = {k: a.base + k for k in ("telemetria", "evento", "status", "comando", "ack")}
bpm_sim, solto = a.bpm, False
forca_buz = forca_led = None
silencio_ate = 0.0
estado_pub, solto_pub = "normal", False
lock = threading.Lock()

def now_ms(): return int(time.time() * 1000)
def g(x, c, w, amp): d = (x - c) / w; return amp * math.exp(-d * d)
def ecg(f):
    v = g(f,.18,.035,.12) - g(f,.285,.01,.12) + g(f,.30,.012,1) - g(f,.318,.012,.25) + g(f,.55,.055,.30)
    return int(1800 + 1700 * v + random.randint(-30, 30))

def classificar(bpm):
    if bpm <= 0: return "sem_sinal"
    return "taquicardia" if bpm > 100 else ("bradicardia" if bpm < 50 else "normal")

def alarme(estado): return solto or estado in ("taquicardia", "bradicardia")

def atuadores(estado):
    silenciado = time.time() < silencio_ate
    auto = alarme(estado) and not silenciado
    buz = auto if forca_buz is None else forca_buz
    led = alarme(estado) if forca_led is None else forca_led
    return buz, led

def on_message(c, _u, msg):
    global silencio_ate, forca_buz, forca_led
    cmd = msg.payload.decode().strip()
    with lock:
        if cmd == "silenciar": silencio_ate = time.time() + 30
        elif cmd == "auto": forca_buz = forca_led = None; silencio_ate = 0
        elif cmd == "buzzer_on": forca_buz = True
        elif cmd == "buzzer_off": forca_buz = False
        elif cmd == "led_on": forca_led = True
        elif cmd == "led_off": forca_led = False
        elif cmd != "ping": return
    c.publish(T["ack"], json.dumps({"cmd": cmd, "ts_ms": now_ms()}))
    print(f"[cmd] {cmd}")

cli = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"emulador-{random.randint(0,99999)}")
cli.will_set(T["status"], "offline", qos=1, retain=True)
cli.on_message = on_message
cli.on_connect = lambda c, *_: (c.subscribe(T["comando"], 1), c.publish(T["status"], "online", retain=True))
cli.connect(a.host, a.port, 30); cli.loop_start()

def teclado():
    global bpm_sim, solto
    for linha in sys.stdin:
        w = linha.split()
        if not w: continue
        if w[0] == "bpm" and len(w) > 1: bpm_sim = float(w[1])
        elif w[0] == "solto": solto = True
        elif w[0] == "conectar": solto = False
        elif w[0] == "sair": cli.publish(T["status"], "offline", retain=True); cli.loop_stop(); cli.disconnect(); import os; os._exit(0)
threading.Thread(target=teclado, daemon=True).start()

print(f"Emulador publicando em {a.host}:{a.port}  base={a.base}  (digite: bpm 130 | solto | conectar | sair)")
fase, buf, t_tel, passo = 0.0, [], time.time(), 0
while True:
    time.sleep(0.01)
    fase = (fase + 0.01 * bpm_sim / 60) % 1
    passo += 1
    if passo % 4 == 0: buf.append(ecg(fase))
    bpm = 0 if solto else int(round(bpm_sim))
    estado = "eletrodo_solto" if solto else classificar(bpm)
    if solto != solto_pub:
        solto_pub = solto
        cli.publish(T["evento"], json.dumps({"device_id":"esp32-ecg","alerta":"eletrodo_desconectado" if solto else "eletrodo_reconectado","bpm":bpm,"lead_ok":not solto,"ts_ms":now_ms()}), retain=True)
    elif not solto and estado != estado_pub:
        estado_pub = estado
        cli.publish(T["evento"], json.dumps({"device_id":"esp32-ecg","alerta":"normalizado" if estado=="normal" else estado,"bpm":bpm,"lead_ok":True,"ts_ms":now_ms()}), retain=True)
    if time.time() - t_tel >= 1:
        t_tel = time.time()
        cli.publish(T["telemetria"], json.dumps({"device_id":"esp32-ecg","bpm":bpm,"adc":buf[-1] if buf else 0,"lead_ok":not solto,"estado":estado,"alarme":alarme(estado),"ts_ms":now_ms(),"ecg":buf}, separators=(",",":")))
        buf = []
