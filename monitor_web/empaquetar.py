"""Empaqueta monitor_web/index.html (comprimido con gzip) dentro del firmware.

Uso:  python empaquetar.py
Genera pagina.h en firmware/synth_ambiente_placa1 y firmware/synth_continuo. Corre esto cada vez que cambies index.html
y vuelve a compilar el firmware.
"""
import gzip
import pathlib

aqui = pathlib.Path(__file__).resolve().parent
html = (aqui / "index.html").read_bytes()
gz = gzip.compress(html, compresslevel=9, mtime=0)
destinos = [aqui.parent / "firmware" / d / "pagina.h" for d in ("synth_ambiente_placa1", "synth_continuo")]

filas = [", ".join(f"0x{b:02x}" for b in gz[i:i + 20]) for i in range(0, len(gz), 20)]
contenido = (
    "// Generado por monitor_web/empaquetar.py a partir de monitor_web/index.html. No editar a mano.\n"
    "#pragma once\n#include <Arduino.h>\n"
    f"const size_t PAGINA_GZ_LARGO = {len(gz)};\n"
    "const uint8_t PAGINA_GZ[] PROGMEM = {\n  " + ",\n  ".join(filas) + "\n};\n"
)
for destino in destinos:
    destino.write_text(contenido, encoding="utf-8")
    print(f"{len(html)} bytes -> {len(gz)} bytes gzip -> {destino}")
