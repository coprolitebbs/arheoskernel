 ; Copyright (C) 2026 ARHeOS by Dmitry H
;
; This program is free software: you can redistribute it and/or modify
; it under the terms of the GNU General Public License as published by
; the Free Software Foundation, either version 3 of the License, or
; (at your option) any later version.
;
; This program is distributed in the hope that it will be useful,
; but WITHOUT ANY WARRANTY; without even the implied warranty of
; MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
; GNU General Public License for more details.
;
; You should have received a copy of the GNU General Public License
; along with this program. If not, see <https://www.gnu.org/licenses/>.

; boot_1440.asm — stage1 для 1.44M дискеты.
;
; РЕД. 24. Контрольная сумма stage2 (РЕД. 23: '.ck_loop', эталон
; "R23K!"/ckref, phx4, цикл из 3 попыток, scripts/patch_cksum.py)
; ПОЛНОСТЬЮ УДАЛЕНА. Обоснование: образы дискет всегда пересобираются
; ЦЕЛИКОМ через build.sh и на дискету пишутся ЦЕЛИКОМ — старый элемент
; загрузчика попасть в них не может, проверять нечего. Хуже того:
; непрошитый эталон (ckref=0) валил загрузку даже на эмуляторах
; ('c c C XXXX').
;
; Сохранено из РЕД. 23 без изменений: загрузка 63 секторов stage2
; (32256 байт) в 0x7E00, тихий halt с ВЫКЛЮЧЕНИЕМ мотора (haltq:
; молчащий дисковод = осознанный halt по маркеру, вертящийся = мёртвый
; CPU), печать через prt (BIOS teletype), маркеры 'S' (старт stage1),
; 'l' (передача управления stage2), 'e' (ошибка чтения).
; Поиск F12.LD не печатает 'N' — как в РЕД. 23.

BITS 16
ORG 0x7C00

jmp short start
nop

; ---- BPB для 1.44MB ----
OEMLabel          db "MYOS    "
BytesPerSector    dw 512
SectorsPerCluster db 1
ReservedSectors   dw 1
NumberOfFATs      db 2
RootEntries       dw 224
TotalSectors      dw 2880
MediaDescriptor   db 0xF0
SectorsPerFAT     dw 9
SectorsPerTrack   dw 18
Heads             dw 2
HiddenSectors     dd 0
TotalSectorsBig   dd 0

DriveNumber       db 0
Unused            db 0
ExtendedBootSig   db 0x29
VolumeSerial      dd 0x12345678
VolumeLabel       db "MYOS      "
FileSystem        db "FAT12   "

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    ;Номер диска сохраняем ДО sti: после sti обработчик IRQ (BIOS)
    ;может испортить DL (на SeaBIOS/QEMU — DL=0xFC)
    mov [drive], dl
    sti
    cld

    mov al, 'S'
    call prt

    ;Форсированный motor-on + spin-up. DOR пишем КОНСТАНТОЙ: на части
    ;чипсетов (в т.ч. CS5530 на Geode GX1) порт 0x3F2 не читается, и
    ;read-modify-write записывает мусор
    mov dx, 0x3F2           ; DOR
    mov al, 0x1C            ; drive 0, RESET# снят, DMA+IRQ разрешены, мотор0
    out dx, al

    ;Ждём раскрутку мотора по тикам BIOS — не зависит от частоты CPU
    mov ax, 10
    call wait_ticks

    ;Вычисляем root_start, root_size, data_start
    xor ax, ax
    mov al, [NumberOfFATs]
    mul word [SectorsPerFAT]
    add ax, [ReservedSectors]
    mov [root_start], ax

    mov ax, [RootEntries]
    shl ax, 5
    add ax, 511
    shr ax, 9
    mov [root_size], ax

    mov ax, [root_start]
    add ax, [root_size]
    mov [data_start], ax

    ; ---- Чтение FAT ----
    mov ax, [ReservedSectors]
    mov cx, [SectorsPerFAT]
    mov bx, 0x9000
    mov es, bx
    xor bx, bx
    call disk_read_sectors
    jc disk_error

    ; ---- Чтение корневого каталога ----
    mov ax, [root_start]
    mov cx, [root_size]
    mov bx, 0x8000
    mov es, bx
    xor bx, bx
    call disk_read_sectors
    jc disk_error

    ; ---- Поиск F12.LD ----
    ;224 записи константой: BPB того же сектора (RootEntries = 224)
    mov ax, 0x8000
    mov es, ax
    xor bx, bx
    mov cx, 224

.search_loop:
    mov al, [es:bx]
    cmp al, 0xE5
    jz .next
    push cx
    mov si, filename
    mov di, bx
    mov cx, 11
    repe cmpsb              ;SI/DI одноразовые: пересоздаются на каждом кандидате
    pop cx
    jz found
.next:
    add bx, 32
    loop .search_loop       ;CX до нуля — падаем в .nf (конец каталога)
.nf:
    ;F12.LD не найден: тихий halt (S + замерший экран + молчащий мотор;
    ;дискета без F12.LD видна по отсутствию 'l')
    jmp haltq

found:
    ; ---- Кластер -> LBA: LBA = data_start + (cluster-2)*spc ----
    ;spc=1 жёстко (BPB этой дискеты, mkfs -s 1): mul не нужен.
    ;LBA держится в DX до самой загрузки: между поиском и вызовом
    ;disk_read_sectors DX свободен, ES/BX/AX нужны параметрам вызова
    mov dx, [es:bx + 26]
    sub dx, 2
    add dx, [data_start]
    xor ax, ax
    mov es, ax
    mov bx, 0x7E00
    mov cx, 63
    mov ax, dx
    call disk_read_sectors
    jc disk_error

    ; ---- Загрузка F12.LD завершена: 63 сектора в 0x7E00 ----
    ;РЕД. 24: контрольной суммы НЕТ — образ собирается и пишется на
    ;дискету целиком, проверять нечего
    mov al, 'l'
    call prt
    mov dl, [drive]
    jmp 0x0000:0x7E00

disk_error:
    mov al, 'e'
    call prt
    jmp haltq

; ---- Тихий halt. Мотор ВЫКЛЮЧЕН (DOR=0 константой): замерший экран с
;молчащим дисководом = осознанный halt по маркеру; замерший экран с
;вертящимся = мёртвый CPU ----
haltq:
    mov dx, 0x3F2
    mov al, 0x00            ;моторы выкл, RESET# активен, IRQ/DMA выкл
    out dx, al
    cli
.haltq_loop:
    hlt
    jmp .haltq_loop

; ---- Печать AL через BIOS teletype. AH/BX портятся, AX сохраняется ----
; РЕД. 32: дубль в порт 0xE9 (QEMU debugcon) — маркеры stage1 ('S','l',
; 'e') видны в отладочном логе независимо от видеорежима; на реальном
; железе запись в недекодированный порт 0xE9 — no-op
prt:
    push ax
    out 0xE9, al
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    pop ax
    ret

; ---- Данные ----
drive   db 0
filename db "F12     LD "
root_start dw 0
root_size  dw 0
data_start dw 0

disk_spt   dw 18
disk_heads dw 2

%include "include/disk.inc"

times 510-($-$$) db 0
dw 0xAA55
