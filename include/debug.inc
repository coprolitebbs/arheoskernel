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

;Вывод на экран

;Один символ: AL = символ
;РЕД. 17: на экран попадают только стандартные символы (0x20-0x7E)
;и перевод строки (13/10). Прочие байты (мусор в переменных фаз,
;управляющие коды) печатаются как '?': лог с экрана всегда можно
;переписать без нестандартных глифов (стрелки и псевдографика
;неудобно переносить в текст)
;РЕД. 32: КАЖДЫЙ символ дублируется в порт 0xE9 (QEMU debugcon).
;Зачем: vbe_init переключает VESA-графику, экран ОЧИЩАЕТСЯ, и все
;маркеры, напечатанные до смены режима ('S','l','e','U','W'), а
;зависимости от эмуляции teletype у VSA — и все после него ('v',
;'a','X','Y','e','Disk error') — на реальной машине невидимы или
;искажены. Порт 0xE9 в QEMU (isa-debugcon) показывает ПОЛНЫЙ след
;независимо от видеорежима; на реальном железе запись в
;недекодированный порт 0xE9 — no-op (вышел на ISA-шину и умер).
debug_char:
    ;push ax
    ;push bx
    ;push cx
    ;push dx
    push si
    push di
    push es
    push ds
    pusha
    cmp al, 13
    je .dc_print
    cmp al, 10
    je .dc_print
    cmp al, 0x20
    jb .dc_sub
    cmp al, 0x7E
    jbe .dc_print
.dc_sub:
    mov al, '?'
.dc_print:
    out 0xE9, al                ; РЕД. 32: дубль в debugcon (см. шапку)
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    popa
    pop ds
    pop es
    pop di
    pop si
    ;pop dx
    ;pop cx
    ;pop bx
    ;pop ax
    ret

;Один ниббл: AL = 0..15
debug_nibble:
    and al, 0x0F
    cmp al, 10
    jb .digit
    add al, 'A' - 10
    jmp .out
.digit:
    add al, '0'
.out:
    jmp debug_char

;Байт: AL
debug_hex_byte:
    push ax
    mov ah, al
    shr al, 4
    call debug_nibble
    mov al, ah
    call debug_nibble
    pop ax
    ret


print_char:
    push ax
    push bx
    out 0xE9, al                ; РЕД. 32: дубль в debugcon (см. шапку)
    ;РЕД. 22: BX НЕ задавался — teletype (int 10h AH=0Eh) писал в
    ;страницу BH, унаследованную от мусора вызывающего кода. На
    ;реальной машине BH часто != 0: все сообщения (S2 TRUNC, Disk
    ;error, KERNEL not found) уходили в НЕВИДИМУЮ страницу, и любой
    ;halt выглядел как тихое зависание без единого знака. BX=0007 —
    ;страница 0, как у debug_char
    mov bx, 0x0007
    mov ah, 0x0E
    int 0x10
    pop bx
    pop ax

    ret

print_string:
    push ax
    push si

.loop:
    lodsb
    test al, al
    jz .done
    call print_char
    jmp .loop

.done:
    pop si
    pop ax

    ret

;Отладка через порт 0xE9 (арифметический метод)
print_debug:
    push ax
    push si
    push dx
    mov dx, 0xE9

.loop:
    lodsb
    test al, al
    jz .done
    out dx, al
    jmp .loop

.done:
    pop dx
    pop si
    pop ax

    ret



debug_hex_nibble:
    ;push dx
    add al, '0'
    cmp al, '9'
    jle .print
    add al, 7

.print:
    mov dx, 0xE9
    out dx, al
    ;pop dx

    ret

;Вывод слова в hex (AX) через порт 0xE9 (сохраняет все регистры)
debug_hex_word:
    push ax
    mov al, ah
    call debug_hex_byte
    pop ax
    call debug_hex_byte
    ret

debug_out_char:
    push ax
    push dx
    mov dx, 0xE9
    out dx, al
    pop dx
    pop ax

    ret


dump_of_catalogue:
        ;ДАМП КОРНЕВОГО КАТАЛОГА (первые 32 байта)
        push si
        push es
        push ds
    mov dx, 0xE9
    mov si, msg_root_dump
    call print_debug
    push es
    push ds
    mov ax, 0x8000
    mov ds, ax
    mov si, 0
    mov cx, 32

dump_root:
    lodsb
    call debug_hex_byte
    mov al, ' '
    out dx, al
    loop dump_root
    mov al, 13
    out dx, al
    mov al, 10
    out dx, al
    pop ds
    pop es
    xor ax, ax
    mov ds, ax
        pop ds
        pop es
        pop si

        ret

cluster_size_debug:
        push ds
        push es
    ;Отладка: cluster и size
    mov dx, 0xE9
    mov si, msg_debug_info
    call print_debug
    mov ax, [cluster]
    call debug_hex_word
    mov al, ' '
    out dx, al
    mov ax, [file_size]
    call debug_hex_word
    mov al, 13
    out dx, al
    mov al, 10
    out dx, al
        pop es
        pop ds

        ret

dump_kernel_16bytes:
        push si
        ;Вывод первых 16 байт ядра
    mov dx, 0xE9
    mov si, msg_debug
    call print_debug
    push ds
    mov ax, 0x2000
    mov ds, ax
    mov si, 0
    mov cx, 16

dump:
    lodsb
    call debug_hex_byte
    mov al, ' '
    out dx, al
    loop dump
    pop ds
    mov al, 13
    out dx, al
    mov al, 10
    out dx, al
    pop si

        ret


dump_ext2:
        push si
        ;Вывод первых 16 байт
    mov dx, 0xE9
    mov si, msg_debug
    call print_debug
    push ds
    mov ax, [cs:ext2_driver_seg]
    mov ds, ax
    mov si, 0
    mov cx, 16

dump2:
    lodsb
    call debug_hex_byte
    mov al, ' '
    out dx, al
    loop dump2
    pop ds
    mov al, 13
    out dx, al
    mov al, 10
    out dx, al
    pop si

        ret


dump_fat12:
        push si
        ;Вывод первых 16 байт
    mov dx, 0xE9
    mov si, msg_debug
    call print_debug
    push ds
    mov ax, [cs:fat12_driver_seg]
    mov ds, ax
    mov si, 0
    mov cx, 16

dump3:
    lodsb
    call debug_hex_byte
    mov al, ' '
    out dx, al
    loop dump3
    pop ds
    mov al, 13
    out dx, al
    mov al, 10
    out dx, al
    pop si

        ret

dump_block:
        push si
        ;Вывод первых 16 байт
    mov dx, 0xE9
    mov si, msg_debug
    call print_debug
    push ds
    mov ax, [cs:block_driver_seg]
    mov ds, ax
    mov si, 0
    mov cx, 64

dump4:
    lodsb
    call debug_hex_byte
    mov al, ' '
    out dx, al
    loop dump3
    pop ds
    mov al, 13
    out dx, al
    mov al, 10
    out dx, al
    pop si

        ret

debug_hex_dword:
    push eax
    push ebx
    push ecx
    mov ebx,eax
    mov ecx,8

.next:
    rol ebx,4
    mov al,bl
    and al,0x0F
    call debug_hex_nibble
    loop .next
    pop ecx
    pop ebx
    pop eax

    ret

;newline
newline:
    push ax
    mov al, 13
    call debug_char
    mov al, 10
    call debug_char
    pop ax
    ret

;Вывод символа AL на экран (BIOS Teletype)
screen_print_char:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push es
    push ds
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    pop ds
    pop es
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    ret

;Вывод строки SI на экран
screen_print_string:
    push ax
    push si
.s_loop:
    lodsb
    test al, al
    jz .s_done
    call screen_print_char
    jmp .s_loop
.s_done:
    pop si
    pop ax
    ret

;Вывод ниббла (4 бита) AL на экран в HEX
screen_hex_nibble:
    push ax
    and al, 0x0F
    add al, '0'
    cmp al, '9'
    jle .sh_print
    add al, 7         ; 'A'-'F'
.sh_print:
    call screen_print_char
    pop ax
    ret

;Вывод байта AL на экран в HEX
screen_hex_byte:
    push ax
    push bx           ;+++ BL временный: BX у вызывателей — указатель
    mov bl, al        ;Сохраняем байт в BL

    shr al, 4         ;Старший ниббл
    call screen_hex_nibble

    mov al, bl        ;Младший ниббл
    call screen_hex_nibble

    pop bx
    pop ax
    ret

;Вывод слова AX на экран в HEX
screen_hex_word:
    push ax
    xchg al, ah       ; Старший байт первый
    call screen_hex_byte
    pop ax
    call screen_hex_byte
    ret

;Вывод dword EAX на экран в HEX
screen_hex_dword:
    push eax
    push ebx
    push ecx
    mov ebx, eax
    mov ecx, 8        ;8 нибблов
.shd_loop:
    rol ebx, 4
    mov al, bl
    call screen_hex_nibble
    loop .shd_loop
    pop ecx
    pop ebx
    pop eax
    ret

;Вывод переноса строки на экран
screen_newline:
    push ax
    mov al, 13
    call screen_print_char
    mov al, 10
    call screen_print_char
    pop ax
    ret

debug_puts:
    push ax
    push si
.next:
    lodsb
    test al, al
    jz .done
    call debug_char
    jmp .next
.done:
    pop si
    pop ax
    ret

;Variables

msg_root_dump   db "Root dump: ", 0
msg_debug_info  db "Cluster/Size: ", 0
msg_debug       db "Kernel bytes: ", 0
