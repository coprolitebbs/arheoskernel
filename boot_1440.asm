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
; РЕД. 23. Ключевой урок РЕД. 18-22: логи гибнут в окнах, где по коду
; висеть нечему ('SlKSlKR01 ' РЕД. 22 — между детектором и bpb_init
; нет НИ ОДНОГО обращения к железу). Единственное объяснение —
; исполняется БИТЫЙ образ stage2: BIOS int 13h на CS5530 умеет
; возвращать порчу при чистом CRC (п.8 шапки fdc_pio.inc), а stage1
; до сих пор НЕ ПРОВЕРЯЛ НИ ОДНОГО байта из 32256 загруженных.
; Проверки РЕД. 22 (12 байт двух маркеров) ловили усечённую загрузку,
; но не порчу середины.
;
; РЕД. 23: ВЕРИФИКАЦИЯ ЗАГРУЖЕННОГО ОБРАЗА ПРЯМО В STAGE1.
;   - после загрузки 63 секторов stage1 считает 16-битную вращающуюся
;     сумму (add + rol) по всем 32256 байтам и сравнивает с эталоном,
;     который build-скрипт (scripts/patch_cksum.py) прошивает в
;     boot-сектор рядом с сигнатурой "R23K!";
;   - не сошлось — маркер 'c' и ПЕРЕЧИТЫВАНИЕ ВСЕГО заново (FAT, корень,
;     поиск, 63 сектора) — до 3 попыток; перечитываются и FAT/корень,
;     потому что порча FAT с чистым CRC даёт ложную цепочку кластеров
;     (stage2 уходит читать чужие сектора — тоже ловится суммой);
;   - все 3 попытки мимо — маркер 'C', печать ФАКТИЧЕСКОЙ суммы четырьмя
;     hex-цифрами (отпечаток содержимого дискеты) и тихий halt
;     (мотор выключен: замерший экран с ВЕРТЯЩИМСЯ дисководом = мёртвый
;     CPU, замерший экран с МОЛЧАЩИМ = осознанный halt по маркеру);
;   - отпечаток на экране дистанционно отличает: битую передачу DMA
;     (сумма плывёт от запуска к запуску), постоянный дефект носителя
;     (сумма стабильна и не равна эталону), несоответствие пары
;     stage1/stage2 (эталон в stage1 от другой сборки — дискета
;     перезаписана не целиком).
;
; Эталон прошивается ПОСЛЕ сборки f12ld.bin, поэтому ckref в исходнике
; равен 0: непрошитый boot-сектор почти гарантированно не пройдёт
; проверку (P ~ 1/65536) и честно назовёт себя отпечатком.

BITS 16
ORG 0x7C00

jmp short start
nop

;BPB для 1.44MB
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

    mov al, 'S'
    call prt

    ;Форсированный motor-on + spin-up. DOR пишем КОНСТАНТОЙ: на части
    ;чипсетов (в т.ч. CS5530 на Geode GX1) порт 0x3F2 не читается, и
    ;read-modify-write "in/or/and/out" записывает мусор (все моторы + drive 3)
    mov dx, 0x3F2           ; DOR
    mov al, 0x1C            ; drive 0, RESET# снят, DMA+IRQ разрешены, мотор0
    out dx, al

    ;Ждём раскрутку мотора по тикам BIOS (~55 мс на тик, ~550 мс на 10 тиков).
    ;Не зависит от частоты CPU, в отличие от пустых циклов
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

    ;РЕД. 23: цикл попыток, BP = счётчик (SI уничтожается в
    ;disk_read_sector, CX/DI живут внутри шагов). Один проход = FAT +
    ;корень + поиск + загрузка 63 секторов + контрольная сумма
    mov bp, 3
    cld
retry:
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
    ;печать 'N' удалена РЕД. 23 ради 3 байт — отпечаток 'C'-пути это
    ;состояние не нужен: дискета без F12.LD видна по отсутствию 'l')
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

    ; ---- РЕД. 23: контрольная сумма образа (add + rol, 16128 слов) ----
    ;Ловит любую однобайтовую порчу, усечение и большинство многобайтовых;
    ;вращение перемешивает позицию, поэтому перестановки слов тоже видны
    mov si, 0x7E00
    mov cx, 16128
    xor dx, dx
.ck_loop:
    lodsw
    add dx, ax
    rol dx, 1
    loop .ck_loop
    cmp dx, [ckref]
    jne .ck_bad
.ck_ok:
    mov al, 'l'
    call prt
    mov dl, [drive]
    jmp 0x0000:0x7E00

.ck_bad:
    mov al, 'c'
    call prt
    dec bp
    jnz retry

    ; ---- 3 попытки мимо: отпечаток фактической суммы и тихий halt ----
    mov al, 'C'
    call prt
    mov ax, dx
    call phx4               ;4 hex-цифры суммы с дискеты — отпечаток содержимого
                            ;и падаем в haltq

; ---- РЕД. 23: тихий halt. Мотор ВЫКЛЮЧЕН (DOR=0): замерший экран с
; молчащим дисководом = осознанный halt по маркеру; замерший экран с
; вертящимся = мёртвый CPU. Раньше эти два состояния не различались ----
haltq:
    mov dx, 0x3F2
    mov al, 0x00            ;моторы выкл, RESET# активен, IRQ/DMA выкл
    out dx, al
    cli
.haltq_loop:
    hlt
    jmp .haltq_loop

disk_error:
    mov al, 'e'
    call prt
    jmp haltq

; ---- Печать AL через BIOS teletype. AH/BX портятся, AX сохраняется ----
prt:
    push ax
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    pop ax
    ret

; ---- Печать AX как 4 hex-цифры (старший ниббл первым). AX сохраняется
;вращением на 4x4=16 бит, CX портится: вызывается только после .ck_bad,
;где CX мёртв. РЕД. 23 (фикс): вращение КОНСТАНТОЙ rol ax,4 на каждой
;итерации — вариант rol ax,cl при loop-декременте CX (4,3,2,1) печатал
;нибблы в неверном порядке (0x1234 -> "1948", проверено симуляцией) ----
phx4:
    push ax
    mov cx, 4
.pn: rol ax, 4
    push ax
    and al, 0x0F
    cmp al, 10
    jb .digit
    add al, 7
.digit:
    add al, '0'
    call prt
    pop ax
    loop .pn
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

;РЕД. 23: сигнатура + эталон контрольной суммы stage2.
;scripts/patch_cksum.py ищет "R23K!" и пишет сумму f12ld.bin в ckref.
;Нулевой ckref в непрошитом boot-секторе = проверка честно провалится
;с отпечатком настоящей суммы (P ложного прохода ~ 1/65536)
cksig db "R23K!"
ckref dw 0x0000

%include "include/disk.inc"

times 510-($-$$) db 0
dw 0xAA55
