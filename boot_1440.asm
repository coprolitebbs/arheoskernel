 ; Copyright (C) 2026 SEFETOS by Dmitry H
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
; РЕД. 33 (2026-12-07). Симптом на Geode GX1 (TA-NC529): тот же образ,
; что работает в QEMU/86Box, на дискете дает "F12.LD не найден"
; (S + тихий haltq) или 'e'; результат зависит от размера/раскладки
; кода (nop/pusha-игры меняют исход). Причина: DMA int 13h пишет
; данные в RAM МИМО кэша GX1 (16 КБ write-back), а строки этих
; адресов в кэше могут остаться валидными со времен POST (память
; тестами BIOS пишется через кэш). Первый CPU-доступ к 0x80000
; (корень) и к 0x7E00 (stage2) обслуживается ИЗ кэша — загрузчик
; "видит" POST-мусор вместо свежих данных. РЕД. 23 случайно
; защищалась: .ck_loop читал через CPU все 32256 байт stage2 —
; 2 полных прохода по кэшу, все stale-строки вытеснялись. РЕД. 24
; убрала цикл — защита исчезла. Замена — явное вытеснение кэша
; evict_cache: чтение 16 КБ чужой памяти (0000:1000..4FFF — вне
; DMA-приемников: корень 0x80000, stage2 0x7E00+, IVT/BDA ниже 0x500)
; заполняет все 1024 строки кэша и вымывает stale-строки. Два вызова:
; перед поиском (свежий корень) и перед jmp 0x7E00 (свежий fetch
; stage2). Тот же прием, что cache_evict в fdc_pio.inc (РЕД. 31
; рев.2). QEMU/86Box кэш эмулируют когерентным — там evict
; недетерминированно безвреден.
; Заодно РЕД. 33:
;  - чтение FAT (9 секторов в 0x9000:0) удалено: stage1 ни разу
;    не читает эти данные (поиск идет по корню, загрузка — по
;    data_start) — минус ~1 с и минус точка отказа на дискете;
;  - cx 63 → 32: f12ld.asm теперь дополняется ровно до 16384 байт
;    (times 16384 в f12ld.asm, STAGE2_SIZE=16384 в build.sh);
;    читать 63 сектора = 31 сектор поверх чужих данных зря;
;  - дубль в порт 0xE9 из prt удален (РЕД. 32) — на реальном
;    железе дебаг на экран (teletype), debugcon больше не нужен.
;
; Сохранено из РЕД. 23 без изменений: загрузка stage2 в 0x7E00,
; тихий halt с ВЫКЛЮЧЕНИЕМ мотора (haltq: молчащий дисковод =
; осознанный halt по маркеру, вертящийся = мёртвый CPU), печать
; через prt (BIOS teletype), маркеры 'S' (старт stage1), 'l'
; (передача управления stage2), 'e' (ошибка чтения).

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

    ; ---- Чтение корневого каталога ----
    ;РЕД. 33: чтение FAT удалено (stage1 эти данные не использует).
    mov ax, [root_start]
    mov cx, [root_size]
    mov bx, 0x8000
    mov es, bx
    xor bx, bx
    call disk_read_sectors
    jc disk_error

    ;РЕД. 33: вытеснение кэша перед поиском — DMA только что положил
    ;корень в 0x80000 МИМО кэша, stale-строки POST-времени обязаны
    ;уйти, иначе cmpsb сравнивает мусор (см. шапку)
    call evict_cache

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
    ;РЕД. 33: 32 сектора = точный размер f12ld (times 16384 в
    ;f12ld.asm, STAGE2_SIZE=16384 в build.sh). При смене размера
    ;stage2 править здесь синхронно
    mov cx, 32
    mov ax, dx
    call disk_read_sectors
    jc disk_error

    ; ---- Загрузка F12.LD завершена: 32 сектора в 0x7E00 ----
    ;РЕД. 33: вытеснение кэша перед прыжком — иначе первые инструкции
    ;stage2 могут быть обслужены stale-строками POST-времени (в РЕД. 23
    ;это случайно делал .ck_loop, см. шапку)
    call evict_cache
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
;РЕД. 33: дубль в порт 0xE9 (РЕД. 32) удален — дебаг на экран
prt:
    push ax
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    pop ax
    ret

; ---- РЕД. 33: вытеснение ВСЕГО кэша GX1 чтением 16 КБ чужой памяти ----
;0000:1000..4FFF — свободная RAM: IVT/BDA ниже 0x500, stage1 0x7C00,
;DMA-приемники (корень 0x80000, stage2 0x7E00+) вне окна. 8192 слов =
;16 КБ = 1024 строки по 16 Б = 4 прохода по всем наборам при любой
;геометрии 16-КБ кэша — stale-строки гарантированно вымыты. Флаги и
;регистры не трогает; DF восстанавливается (BIOS может оставить STD)
evict_cache:
    push ax
    push cx
    push si
    push ds
    xor ax, ax
    mov ds, ax
    mov si, 0x1000
    mov cx, 0x2000
    cld
    rep lodsw
    pop ds
    pop si
    pop cx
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
