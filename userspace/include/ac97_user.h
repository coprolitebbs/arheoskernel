/*
 * Copyright (C) 2026 ARHeOS by Dmitry H
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef AC97_USER_H
#define AC97_USER_H

//ac97_user.h — общий заголовок драйвера AC'97 и его Ring 3 клиентов.
//Включается и драйвером (drivers/ac97_driver/ac97_driver.c), и
//пользовательскими программами (userspace/examples/beep/beep.c),
//чтобы раскладка op-кодов и shared-структуры совпадали у обеих сторон.
//
//Схема работы Ring 3 с драйвером (см. drv_format.h, drv_user_api_t):
//  1. h = drv_open("ac97")                       — SYS_DRV_OPEN
//  2. drv_ioctl(h, DRV_IOCTL_GET_SHARED, &map)   — отобразить shared-блок
//     (control-блок + кольцевой буфер семплов) в свою память;
//  3. дальше программа пишет семплы в кольцо и двигает ctl->sw_pos сама,
//     а драйвер по таймеру (IRQ0) двигает ctl->hw_pos и подкармливает
//     контроллер (LVI) — системных вызовов в горячем цикле нет;
//  4. управление (старт/стоп/параметры/громкость) — через drv_ioctl.

#include <stdint.h>
#include <stddef.h>
#include "syscall.h"
#include "../../drivers/include_drivers/drv_format.h"
#include "../../drivers/include_drivers/driver_sound_layer.h"

//Имя драйвера в реестре менеджера (drv_user.c)
#define AC97_DRV_NAME "ac97"

//---------------- op-коды SYS_DRV_IOCTL (приватные, с базы 0x100) --------
#define AC97_OP_GET_INFO     0x101  //arg = ac97_info_t* (out)
#define AC97_OP_SET_PARAMS   0x102  //arg = ac97_params_t* (только в STOPPED)
#define AC97_OP_PREPARE      0x103  //arg = NULL
#define AC97_OP_START        0x104  //arg = NULL
#define AC97_OP_STOP         0x105  //arg = NULL
#define AC97_OP_SET_VOLUME   0x106  //arg = ac97_volume_t*
#define AC97_OP_GET_VOLUME   0x107  //arg = ac97_volume_t* (out; ch выбирает канал)

//---------------- состояния потока (ac97_ctl_t.state) --------------------
#define AC97_ST_STOPPED      0
#define AC97_ST_RUNNING      1

//---------------- карта shared-памяти ------------------------------------
//Раскладка блока, отдаваемого через DRV_IOCTL_GET_SHARED:
//
//  offset 0x000        control-страница: ac97_ctl_t + BDL контроллера
//                      (BDL — по offset 0x100, 32 записи x 8 байт;
//                      Ring 3 не должен писать в первые 4 КБ блока!)
//  offset 0x1000       кольцевой буфер семплов (nbufs * buf_bytes байт)
//
//Кольцо — это ровно BDL-буферы контроллера: i-й буфер железа лежит в
//кольце по смещению i*buf_bytes, физических копий данных нет.
//Позиции sw_pos/hw_pos — МОНОТОННЫЕ счетчики байт от начала потока
//(не индексы кольца); позиция в кольце = pos % ring_bytes.
//
//Порядок обновления: producer (Ring 3) сначала пишет семплы, ПОТОМ
//увеличивает ctl->sw_pos; потребитель (драйвер по таймеру) сначала
//читает sw_pos, потом двигает hw_pos. Оба — 32-битные выровненные
//volatile-записи, атомарность на x86 достаточна. Shared-память
//отображается uncached (DRV_SHARED_UC) — видима устройству сразу.

#define AC97_CTL_MAGIC       0x30374341u   // "AC97" LE
#define AC97_CTL_ABI         1

typedef struct ac97_ctl
{
    uint32_t magic;               //AC97_CTL_MAGIC
    uint32_t abi;                 //AC97_CTL_ABI
    uint32_t enabled;             //устройство найдено и инициализировано
    uint32_t rate;                //текущая частота дискретизации, Гц
    uint32_t channels;            //число каналов (2 = стерео)
    uint32_t format;              //SND_FMT_S16_LE
    uint32_t ring_off;            //смещение кольца семплов от начала блока
    uint32_t ring_bytes;          //размер кольца, байт (nbufs * buf_bytes)
    uint32_t buf_bytes;           //размер одного BDL-буфера, байт
    uint32_t nbufs;               //число буферов в BDL/кольце

    volatile uint32_t sw_pos;     //[Ring 3] записано байт (монотонно)
    volatile uint32_t hw_pos;     //[драйвер] проиграно байт (монотонно)
    volatile uint32_t state;      //AC97_ST_*
    volatile uint32_t underruns;  //число опустошений кольца (DMA остановился)
    volatile uint32_t overruns;   //резерв: пользователь обогнал более кольца

    uint32_t reserved[56];        //хвост control-страницы; за структурой
                                  //(offset 0x100) лежит BDL контроллера
} ac97_ctl_t;

//---------------- параметры потока ----------------------------------------
//v1 поддерживает единственный формат SND_FMT_S16_LE (стерео или моно);
//частота — любая из дискретного набора при VRA-кодеке, иначе 48000.
typedef struct ac97_params
{
    uint32_t rate;                //Гц (48000/44100/...)
    uint32_t channels;            //1 или 2
    uint32_t format;              //SND_FMT_S16_LE
} ac97_params_t;

typedef struct ac97_volume
{
    uint32_t channel;             //SND_MIX_CH_MASTER или SND_MIX_CH_PCM
    uint8_t  left;                //0..100
    uint8_t  right;               //0..100
} ac97_volume_t;

//---------------- карточка драйвера (AC97_OP_GET_INFO) --------------------
typedef struct ac97_info
{
    uint32_t abi;                 //AC97_CTL_ABI
    uint32_t enabled;             //контроллер найден
    uint32_t vendor_id1;          //ID1 кодека (0x8384 в QEMU)
    uint32_t vendor_id2;          //ID2 кодека (0x7600 в QEMU)
    uint32_t vra;                 //кодек поддерживает переменную частоту
    uint32_t rate;                //текущая частота
    uint32_t state;               //AC97_ST_*
    uint32_t underruns;
    uint32_t hw_pos;              //снимок позиции (монотонно)
    uint32_t pci_bdf;             //PCI_BDF(bus,dev,func) контроллера
} ac97_info_t;

//---------------- пользовательские обертки (userspace/lib/udrv.c) ---------
int drv_open(const char *name);
int drv_ioctl(int handle, uint32_t op, void *arg, uint32_t size);
int drv_close(int handle);

#endif /* AC97_USER_H */
