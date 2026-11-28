#!/usr/bin/env python3
"""Gera wokwi/sketch.ino (arquivo único) a partir de firmware/monitor_cardiaco/.
O Wokwi aceita multi-arquivo, mas um único sketch é mais fácil de colar no editor web."""
import pathlib, re
raiz = pathlib.Path(__file__).resolve().parent.parent
fw = raiz / "firmware" / "monitor_cardiaco"
ino = (fw / "monitor_cardiaco.ino").read_text()
hdr = (fw / "ecg_detector.h").read_text()
hdr = re.sub(r"#ifndef ECG_DETECTOR_H\n#define ECG_DETECTOR_H\n", "", hdr)
hdr = hdr.rsplit("#endif", 1)[0]
ino = ino.replace('#include "ecg_detector.h"', "// ---- ecg_detector.h (incorporado) ----\n" + hdr + "// ---- fim ecg_detector.h ----")
(raiz / "wokwi" / "sketch.ino").write_text(ino)
(raiz / "wokwi" / "ecg_detector.h").unlink(missing_ok=True)
print("wokwi/sketch.ino gerado")
