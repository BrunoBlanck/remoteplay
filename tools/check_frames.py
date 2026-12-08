"""Confere um .h264 gravado com o padrao de teste (rp-pattern ou --synthetic).

Le o numero do frame (16 blocos binarios na linha de cima) em cada frame
decodificado e informa frames pulados, repetidos e ilegiveis.

Uso: python tools/check_frames.py teste.h264 [--fps 60]
Precisa de: pip install opencv-python
"""
import argparse
import sys

import cv2


def read_counter(img):
    h, w = img.shape[:2]
    blk = w / 20.0
    gray = cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
    value = 0
    for b in range(16):
        x0, x1 = int(blk * (2 + b) + blk * 0.25), int(blk * (3 + b) - blk * 0.25)
        y0, y1 = int(blk * 1.25), int(blk * 1.75)
        m = float(gray[y0:y1, x0:x1].mean())
        if 70 < m < 185:  # nem preto nem branco: bloco borrado
            return None
        if m >= 185:
            value |= 1 << b
    return value


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("file")
    ap.add_argument("--fps", type=float, default=60)
    a = ap.parse_args()

    cap = cv2.VideoCapture(a.file, cv2.CAP_FFMPEG)
    counters = []
    unreadable = 0
    while True:
        ok, img = cap.read()
        if not ok:
            break
        c = read_counter(img)
        if c is None:
            unreadable += 1
        counters.append(c)

    valid = [c for c in counters if c is not None]
    if not valid:
        print("Nenhum frame com o padrao de teste encontrado.")
        return 2

    skipped = repeated = 0
    worst_gap = 1
    prev = None
    for c in counters:
        if c is None:
            continue
        if prev is not None:
            d = (c - prev) & 0xFFFF
            if d == 0:
                repeated += 1
            elif d > 1:
                skipped += d - 1
                worst_gap = max(worst_gap, d)
        prev = c

    span = ((valid[-1] - valid[0]) & 0xFFFF) + 1
    print(f"frames no arquivo:   {len(counters)}")
    print(f"ilegiveis:           {unreadable}")
    print(f"numeracao:           {valid[0]} .. {valid[-1]} ({span} frames gerados)")
    print(f"pulados:             {skipped}  (maior salto: {worst_gap})")
    print(f"repetidos:           {repeated}")
    print(f"aproveitamento:      {100.0 * (span - skipped) / span:.2f}%")
    ok = skipped == 0 and repeated == 0 and unreadable == 0
    print("RESULTADO:", "OK - nenhum frame perdido" if ok else "FALHOU")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
