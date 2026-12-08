# Драйвер Sound Blaster 16 (drivers/sb16_driver) и универсальный
# механизм конфигурирования драйверов

## Что это

`sb16.drv` — драйвер Sound Blaster 16 (DSP 4.x), построенный по той же
архитектуре, что и AC97-драйвер (`drivers/ac97_driver`): .drv-модуль
(DRV1) из `/adrv` по boot.cfg, snd_driver_t -> sound_layer.c,
drv_user_api_t (ioctl + timer_poll + shared-память) -> drv_user.c,
zero-copy кольцо через DRV_IOCTL_GET_SHARED, единый набор SND_UOP_* —
программы uaudio-lib (sine, beep) не знают, какое железо под ними.

Где живёт железо:

- QEMU: `-device sb16,audiodev=...` (iobase=0x220, irq=5, dma=1, dma16=5,
  DSP 4.5);
- Geode GX1: VSA (SMM-код BIOS) эмулирует SB16; настройки задаются в
  BIOS Setup (дефолт 0x220/5/1/5 — на этой схеме проверена Warcraft II).

## Воспроизведение

ISA DMA (8237) в режиме auto-init: контроллер сам циклически читает
ОДИН непрерывный буфер-кольцо 32 КБ, выровненный на границу 128 КБ
(тогда он целиком в 64-КБ странице 8-битного канала и в 128-КБ странице
16-битного — ограничение 8237). Ring 3 пишет семплы прямо в кольцо и
двигает ctl->sw_pos; драйвер по timer_poll (IRQ0, 100 Гц) считает
позицию железа по счетчику канала DMA (remaining + wrap-детект), как
AC97-драйвер по CIV/PICB. Прерывания устройства не используются
(IRQ5/7 замаскированы в PIC после pic_init) — одинаково работает на
QEMU, 86Box и реальном железе.

Каналы: 16-битный путь — st.hdma (5..7), 8-битный — st.dma (1..3).
Форматы: S16_LE (hdma), S8/U8 (dma), 5000..44100 Гц, моно/стерео.

## Верификация старта и деградация

`sb16_do_start()` программирует DMA ДО команды DSP (канонический
порядок DOS-драйверов; QEMU i8257 обрабатывает DREQ по событию).
`timer_poll` проверяет, что позиция поехала: если за ~0.4 с при
залитых данных hw_pos стоит — поток тихо перезапускается (повтор
DSP-последовательности, до двух раз). Если и после этого передачи не
идут (на части сборок QEMU 16-битный канал i8257 не работает, см.
ниже), драйвер останавливает поток и ставит флаг `hdma_broken`:
SND_UOP_SET_PARAMS для S16_LE возвращает SND_ERR_BADFORMAT, и
приложение может упасть на 8-битный формат (пример — sine.c:
S16_LE -> S8). Флаг сбрасывается при пере-детекте
(SB16_OP_APPLY_CONFIG).

## Универсальный механизм конфигурирования драйверов

Конвенция: у каждого .drv есть текстовый конфиг
`/config/drivers/<имя>.cfg` (формат ядерного парсера config.c:
секции, ключ=значение). boot.cfg остаётся чистым списком ЧТО грузить.

Ядро пришивает драйверу указатели на config.c (drv_cfg_api_t,
drivers/include_drivers/drv_config.h) через новое хвостовое поле
snd_driver_t->cfg_api, аlate_init() (второе хвостовое поле) вызывает
sound_layer_register_driver ПОСЛЕ пришивки рантайма — драйвер читает
свой конфиг и завершает детект, ещё не попав в реестр. Для не-звуковых
драйверов та же схема повторяется вставкой двух полей в их ABI.

Правка из Ring 3: утилита `sbconfig` (/BIN/SBCONFIG.BIN):

    sbconfig                 — карточка драйвера + конфиг
    sbconfig apply           — перечитать конфиг, пере-детект DSP
    sbconfig probe           — apply с включенным probe=1 (scan ISA-ряда)
    sbconfig set io=0x220 irq=5 dma=1 hdma=5 probe=0
                             — записать конфиг + применить немедленно

Почему не «спросить у BIOS»: на Geode GX1 настройки SB16 задаёт BIOS
Setup, но стандартного программного запроса у VSA нет. Поэтому дефолты
драйвера равны BIOS-дефолтам, а несовпадение правится конфигом или
sbconfig. На ISA PnP-платах ресурсы вообще раздаются PnP-протоколом —
там конфиг обязателен. Прецеденты: Linux /etc/modprobe.d + module
params, FreeBSD /boot/device.hints, Solaris /kernel/drv/*.conf,
Windows registry Parameters, DOS CONFIG.SYS DEVICE=... с параметрами.

Диагностика детекта унифицирована: snd_driver_t->debug1 = SND_DIAG_*
(SND_DIAG_NO_HW / BAD_RESOURCE / NOT_READY / PROBE_FAILED),
use_drivers.c печатает расшифровку и НЕ останавливает загрузку при
отсутствии железа. Драйвер с ненулевым debug1 регистрируется (можно
открыть по имени и спросить карточку), но алиас "sound" не получает.

## Проверка в QEMU (проверено на сборке 10.0.x в песочнице)

    qemu-system-i386 -M pc -m 32 \
      -audiodev wav,id=snd0,path=/tmp/ac97.wav \
      -audiodev wav,id=snd1,path=/tmp/sb16.wav \
      -device AC97,audiodev=snd0 -device sb16,audiodev=snd1 \
      -drive file=arheos.img,format=raw,if=floppy

Каждому аудиоустройству — СВОЙ audiodev: у wav-бэкенда mixing engine
держит 1 голос на направление, и ac97.po занимает его при старте.
Голоса ac97.pi/ac97.mc (capture) на wav-бэкенде не создаются —
сообщения «Could not create a backend for voice ac97.pi/mc» штатны.
На macOS c coreaudio аналогично: бэкенд output-only, обе входных
голосовых линии AC97 не открываются — это безвредно.

Найденный нюанс сборок QEMU 10.x из песочницы: 16-битный ISA DMA (ch5)
в комбинации sb16+wav не начинает передач при формально корректном
программировании (проверено по исходникам: декодирование портов
i8257 offset-based, mode/mask/DREQ корректны). Драйвер детектирует это
автоматически: верификация старта -> 2 тихих перезапуска -> стоп +
hdma_broken -> sine.c падает на 8-битный S8 и играет дальше. Явно
отключить 16-бит можно конфигом: `hdma=0`. На реальном Geode (VSA) и
86Box 16-битный путь — основной; проверка на железе за автором.

## Состав патча

- drivers/include_drivers/drv_config.h          — drv_cfg_api_t
- drivers/include_drivers/driver_sound_layer.h  — SND_DIAG_*, хвост ABI
  (late_init, cfg_api)
- drivers/sb16_driver/sb16_driver.c, sb16_start.asm — драйвер
- sound_layer.c — kernel_cfg_api, пришивка cfg_api, late_init,
  гейт автопереключения по debug1
- use_drivers.c — SND_DIAG_*, печать longname, без for(;;) на отсутствующем железе
- userspace/include/sb16_user.h  — SB16_OP_* + sb16_info_t
- userspace/examples/sbconfig/sbconfig.c — утилита настройки
- userspace/examples/sine/sine.c — stall-контроль + S8-фолбэк
- userspace/filesystem/config/drivers/sb16.cfg — конфиг драйвера
- userspace/filesystem/config/boot/boot.cfg — слот driver_5
- Makefile, build.sh — сборка драйвера/утилиты, образы FAT12/ext2
