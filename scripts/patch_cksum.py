#!/usr/bin/env python3
# patch_cksum.py — РЕД. 23: прошить эталон контрольной суммы stage2 в boot-сектор.
#
# Считает 16-битную вращающуюся сумму (add + rol на каждое слово) по всем
# 32256 байтам bin/f12ld.bin — РОВНО ТА ЖЕ формула, что в boot_1440.asm
# ('.ck_loop': lodsw / add dx,ax / rol dx,1) — и записывает её в слово
# ckref, следующее за сигнатурой "R23K!" в bin/boot_1440.bin.
#
# Использование: python3 scripts/patch_cksum.py bin/f12ld.bin bin/boot_1440.bin
# Вызывается build.sh сразу после сборки обоих бинарей. Если шаг пропущен,
# ckref остаётся 0 и stage1 на машине честно провалит проверку с отпечатком
# фактической суммы ('c c C XXXX') — сборка не прошла патчер.
import sys

def cksum_rol16(data: bytes) -> int:
    acc = 0
    for i in range(0, len(data), 2):
        w = data[i] | (data[i + 1] << 8)
        acc = (acc + w) & 0xFFFF
        acc = ((acc << 1) | (acc >> 15)) & 0xFFFF   # rol 1
    return acc

def main():
    if len(sys.argv) != 3:
        print("usage: patch_cksum.py <f12ld.bin> <boot_1440.bin>")
        return 1
    stage2 = open(sys.argv[1], "rb").read()
    stage1 = bytearray(open(sys.argv[2], "rb").read())
    if len(stage2) != 32256:
        print("ERROR: %s is %d bytes, expected 32256 (63 sectors)" % (sys.argv[1], len(stage2)))
        return 1
    sig = stage1.find(b"R23K!")
    if sig < 0:
        print("ERROR: signature 'R23K!' not found in %s (stale boot_1440.asm?)" % sys.argv[2])
        return 1
    if stage1.find(b"R23K!", sig + 1) >= 0:
        print("ERROR: signature 'R23K!' is not unique in %s" % sys.argv[2])
        return 1
    ref = sig + len(b"R23K!")
    ck = cksum_rol16(stage2)
    if ck == 0:
        print("ERROR: checksum is zero — cannot distinguish from unpatched ckref")
        return 1
    stage1[ref] = ck & 0xFF
    stage1[ref + 1] = (ck >> 8) & 0xFF
    open(sys.argv[2], "wb").write(bytes(stage1))
    print("RED23 cksum: 0x%04X patched into %s at offset 0x%X" % (ck, sys.argv[2], ref))
    return 0

if __name__ == "__main__":
    sys.exit(main())
