#!/usr/bin/env python3
"""Mede a latência do sistema (exigência do enunciado: 4 medições por sensor/atuador).

Executar com o ESP32 (Wokwi) ligado e conectado ao broker:
  python medir_latencia.py                  # mede tudo e grava medicoes.json/.csv/.png
  python medir_latencia.py --so-sensor      # apenas AD8232
  python medir_latencia.py --so-atuadores   # apenas buzzer e LED

Métodos
  Sensor (AD8232): o firmware grava o instante da detecção (ts_ms, NTP) no evento
    "eletrodo_desconectado". Latência = instante de chegada neste script - ts_ms.
    Você precisa mover a chave LO+ no Wokwi 4 vezes (o script avisa quando).
  Atuadores (buzzer/LED): o script publica o comando, anotando t0. O ESP32 aciona o
    pino e responde em .../ack com o instante da ação (ts_ms). Latência = ts_ms - t0.
    O RTT (comando -> ack recebido) também é registrado.
  Observação: os relógios do PC e do ESP32 são sincronizados por NTP, então a
  precisão é de dezenas de ms; valores negativos indicam desvio de relógio.
  Com --calibrar (recomendado no Wokwi): o simulador roda em tempo menor que 100% e seu
  relógio atrasa em relação ao real. O script envia "ping" a cada 1 s; cada ack dá um
  ponto (ts_ms do ESP32, instante real = t0 + RTT/2). O desvio do relógio é interpolado
  entre esses pontos e descontado de cada medição (erro residual ~ metade do RTT).
"""
import argparse, csv, json, statistics, sys, time, queue, threading, bisect
import paho.mqtt.client as mqtt

p = argparse.ArgumentParser()
p.add_argument("--host", default="broker.hivemq.com")
p.add_argument("--port", type=int, default=1883)
p.add_argument("--base", default="upm/ods3/ecg-monitor/")
p.add_argument("--n", type=int, default=4)
p.add_argument("--so-sensor", action="store_true")
p.add_argument("--so-atuadores", action="store_true")
p.add_argument("--saida", default="medicoes")
p.add_argument("--calibrar", action="store_true",
               help="corrige o desvio/deriva do relogio do ESP32 usando 'ping' a cada 1 s (use no Wokwi, que roda abaixo de 100%% da velocidade)")
a = p.parse_args()

fila = queue.Queue()
def now_ms(): return time.time() * 1000
pings = []        # (ts_ack_esp, deslocamento = ts_esp - tempo_real)
ultimo_ping_t0 = [None]
def on_message(_c, _u, m):
    if m.retain: return   # ignora mensagens retidas antigas (ts_ms desatualizado)
    try:
        t, tp, j = now_ms(), m.topic[len(a.base):], json.loads(m.payload.decode())
        if tp == "ack" and j.get("cmd") == "ping" and ultimo_ping_t0[0]:
            t0 = ultimo_ping_t0[0]; pings.append((j["ts_ms"], j["ts_ms"] - (t0 + (t - t0) / 2))); return
        fila.put((t, tp, j))
    except Exception: pass

def deslocamento(ts):
    """Desvio (ms) do relógio do ESP32 em relação ao real no instante ts (interpolado)."""
    if not pings: return 0.0
    xs = [q[0] for q in pings]; i = bisect.bisect_left(xs, ts)
    if i == 0: return pings[0][1]
    if i >= len(pings): return pings[-1][1]
    (x0, y0), (x1, y1) = pings[i - 1], pings[i]
    return y0 + (y1 - y0) * (ts - x0) / (x1 - x0) if x1 != x0 else y0

cli = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"medidor-{int(time.time())}")
cli.on_message = on_message
cli.connect(a.host, a.port, 30)
cli.subscribe([(a.base + "evento", 0), (a.base + "ack", 0)])
cli.loop_start()
time.sleep(1)

def _pinger():
    while True:
        ultimo_ping_t0[0] = now_ms(); cli.publish(a.base + "comando", "ping"); time.sleep(1)
if a.calibrar:
    threading.Thread(target=_pinger, daemon=True).start(); time.sleep(4)
    print(f"calibracao: {len(pings)} pings recebidos")

def esperar(topico, filtro, timeout):
    fim = time.time() + timeout
    while time.time() < fim:
        try: t, tp, j = fila.get(timeout=0.2)
        except queue.Empty: continue
        if tp == topico and filtro(j): return t, j
    return None, None

res = []   # (num, dispositivo, ms, ms_rtt)
brutos = []  # (num, dispositivo, tipo, recebido, ts_esp, t0, rtt) - convertido em res no fim

if not a.so_atuadores:
    print(f"\n== SENSOR AD8232: mova a chave LO+ no Wokwi {a.n} vezes (solto -> conectado) ==")
    for i in range(1, a.n + 1):
        print(f"  medicao {i}/{a.n}: SOLTE o eletrodo (chave LO+ para 3V3)...")
        t, j = esperar("evento", lambda j: j.get("alerta") == "eletrodo_desconectado", 120)
        if not t: sys.exit("tempo esgotado esperando o evento")
        brutos.append((i, "Sensor AD8232", "sensor", t, j["ts_ms"], None, None))
        print(f"    evento recebido (ts_ms={j['ts_ms']}). Reconecte o eletrodo.")
        esperar("evento", lambda j: j.get("alerta") == "eletrodo_reconectado", 120)

if not a.so_sensor:
    for nome, on, off in (("Atuador buzzer", "buzzer_on", "buzzer_off"), ("Atuador LED", "led_on", "led_off")):
        print(f"\n== {nome.upper()} ==")
        for i in range(1, a.n + 1):
            t0 = now_ms(); cli.publish(a.base + "comando", on)
            t1, j = esperar("ack", lambda j: j.get("cmd") == on, 10)
            if not t1: sys.exit("sem ack do ESP32 (ele esta online e conectado ao broker?)")
            brutos.append((i, nome, "atuador", t1, j["ts_ms"], t0, t1 - t0))
            print(f"  medicao {i}/{a.n}: ack recebido, RTT {t1 - t0:.0f} ms")
            cli.publish(a.base + "comando", off); esperar("ack", lambda j: j.get("cmd") == off, 10); time.sleep(0.5)
    cli.publish(a.base + "comando", "auto")

if a.calibrar: time.sleep(2)   # pings depois da ultima medicao, para interpolar
for (i, nome, tipo, recebido, ts, t0, rtt) in brutos:
    off = deslocamento(ts) if a.calibrar else 0.0
    real = ts - off                       # instante real estimado do evento/acao
    ms = (recebido - real) if tipo == "sensor" else (real - t0)
    res.append((i, nome, ms, rtt))
    print(f"  {nome} #{i}: {ms:.0f} ms" + (f" (RTT {rtt:.0f} ms, desvio de relogio {off:.0f} ms)" if rtt else f" (desvio de relogio {off:.0f} ms)"))
cli.loop_stop()
disp = list(dict.fromkeys(r[1] for r in res))
medias = {d: statistics.mean(r[2] for r in res if r[1] == d) for d in disp}
json.dump({"medicoes": [dict(num=r[0], dispositivo=r[1], tempo_ms=round(r[2], 1), rtt_ms=None if r[3] is None else round(r[3], 1)) for r in res],
           "medias_ms": {d: round(m, 1) for d, m in medias.items()}, "broker": f"{a.host}:{a.port}", "gerado_em": time.strftime("%Y-%m-%d %H:%M:%S")},
          open(a.saida + ".json", "w"), indent=2, ensure_ascii=False)
with open(a.saida + ".csv", "w", newline="") as f:
    w = csv.writer(f); w.writerow(["num", "dispositivo", "tempo_ms", "rtt_ms"])
    for r in res: w.writerow([r[0], r[1], round(r[2], 1), "" if r[3] is None else round(r[3], 1)])

import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt, numpy as np
fig, ax = plt.subplots(figsize=(7, 3.6)); larg = 0.8 / (a.n + 1); x = np.arange(len(disp))
for k in range(a.n):
    ax.bar(x + k * larg, [next((r[2] for r in res if r[1] == d and r[0] == k + 1), 0) for d in disp], larg, label=f"Medição {k+1}")
ax.bar(x + a.n * larg, [medias[d] for d in disp], larg, label="Média", color="#111")
ax.set_xticks(x + a.n * larg / 2); ax.set_xticklabels(disp); ax.set_ylabel("Tempo de resposta (ms)")
ax.set_title("Latência por sensor/atuador"); ax.legend(fontsize=7, ncol=3); fig.tight_layout(); fig.savefig(a.saida + ".png", dpi=200)
print("\nMédias (ms):", {d: round(m, 1) for d, m in medias.items()}, "\nGerados:", a.saida + ".json/.csv/.png")
