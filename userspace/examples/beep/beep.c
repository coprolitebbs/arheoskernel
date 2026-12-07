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

//beep.c — тест драйверного ioctl-интерфейса на примере AC97.
//
//Демонстрирует всю схему: системных вызовов в горячем цикле НЕТ.
//  1. drv_open("ac97")                    — один syscall SYS_DRV_OPEN;
//  2. drv_ioctl(GET_SHARED)               — один syscall, раздается общая память;
//  3. старт/стоп — по одному syscall SND_UOP_START/SND_UOP_STOP
//     (универсальные звуковые op-коды, одинаковые у всех звуковых
//     драйверов; AC97-специфичный AC97_OP_GET_INFO использует только
//     для карточки кодека);
//  4. само воспроизведение: Ring 3 пишет семплы прямо в shared-кольцо и
//     двигает ctl->sw_pos, позиция железа приходит через ctl->hw_pos,
//     который обновляет driver timer_poll из IRQ0.
//
//Сигнал: 440 Гц, треугольник, 5 секунд, стерео S16_LE, целочисленная
//арифметика (без FPU и 64-битного деления).

#include "../../include/ustd.h"
#include "../../include/udrv.h"
#include "../../include/ac97_user.h"

#define BEEP_FREQ_HZ     440u
#define BEEP_SECONDS     5u
#define BEEP_AMPLITUDE   12000        //~ -14 dBFS
//step = FREQ * 2^32 / RATE; 2^32/48000 = 89590 (целочисленное приближение)
#define PHASE_STEP       (BEEP_FREQ_HZ * 89590u)

#define START_BUFFERS    8            //столько буферов залить до START

static uint32_t beep_frame(int16_t *out, uint32_t frames, uint32_t rate,
                           uint32_t *phase)
{
    (void)rate;
    //Генерируем frames стерео-кадров треугольной волны; возврат — число
    //записанных БАЙТ (frames * каналы * 2)
    for (uint32_t i = 0; i < frames; i++)
    {
        uint32_t p16 = (*phase >> 16) & 0xFFFFu;
        int32_t v;
        if (p16 < 0x8000u) v = (int32_t)(p16 - 0x4000u);      //-0x4000..0x3FFF
        else               v = (int32_t)(0xC000u - p16);      //+0x3FFF..-0x4000
        v = v * (int32_t)BEEP_AMPLITUDE / 0x4000;
        *phase += PHASE_STEP;
        int16_t s = (int16_t)v;
        out[i * 2 + 0] = s;
        out[i * 2 + 1] = s;
    }
    return frames * 2 * 2;
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;

    u_printf(16, 200, 0x00FFFF00, "beep: opening driver '%s'...", AC97_DRV_NAME);
    int h = drv_open(AC97_DRV_NAME);
    if (h < 0)
    {
        u_printf(16, 232, 0x00FF4040, "beep: drv_open failed: %d", h);
        return 1;
    }

    ac97_info_t info;
    if (drv_ioctl(h, AC97_OP_GET_INFO, &info, sizeof(info)) != 0)
    {
        u_printf(16, 232, 0x00FF4040, "beep: GET_INFO failed");
        drv_close(h);
        return 1;
    }
    if (!info.enabled)
    {
        u_printf(16, 232, 0x00FF4040, "beep: ac97 disabled (no controller)");
        drv_close(h);
        return 1;
    }
    u_printf(16, 232, 0x00FFFF00, "beep: codec %x:%x enabled=%d vra=%d rate=%d",
             info.vendor_id1, info.vendor_id2, info.enabled, info.vra, info.rate);

    //Отображаем shared-блок драйвера в свою память
    drv_shared_map_t map;
    if (drv_ioctl(h, DRV_IOCTL_GET_SHARED, &map, sizeof(map)) != 0)
    {
        u_printf(16, 264, 0x00FF4040, "beep: GET_SHARED failed");
        drv_close(h);
        return 1;
    }
    ac97_ctl_t *ctl = (ac97_ctl_t *)map.user_va;
    uint8_t *ring = (uint8_t *)map.user_va + ctl->ring_off;
    u_printf(16, 264, 0x00FFFF00, "beep: shared @%x size=%d ring=%d buf=%d x%d",
             map.user_va, map.size, ctl->ring_bytes, ctl->buf_bytes, ctl->nbufs);

    //Параметры: 48 кГц стерео S16_LE (значения по умолчанию драйвера)
    snd_uparams_t prm;
    prm.rate = 48000; prm.channels = 2; prm.format = SND_FMT_S16_LE;
    if (drv_ioctl(h, SND_UOP_SET_PARAMS, &prm, sizeof(prm)) != 0)
    {
        u_printf(16, 296, 0x00FF4040, "beep: SET_PARAMS failed");
        drv_close(h);
        return 1;
    }
    if (drv_ioctl(h, SND_UOP_PREPARE, 0, 0) != 0)
    {
        u_printf(16, 296, 0x00FF4040, "beep: PREPARE failed");
        drv_close(h);
        return 1;
    }

    uint32_t rate = ctl->rate;
    uint32_t ring_size = ctl->ring_bytes;
    uint32_t bufb = ctl->buf_bytes;
    //Длина потока: 5 c, округленная вниз до целых буферов — DMA подкармливается
    //только полными буферами, хвост короче буфера не сыграет и beep завис бы
    uint32_t total_bytes = (rate * 2 * 2 * BEEP_SECONDS / ctl->buf_bytes)
                           * ctl->buf_bytes;

    //Прелоад: START_BUFFERS буферов, чтобы DMA стартовал с запасом
    uint32_t phase = 0;
    uint32_t sw = 0;
    for (uint32_t k = 0; k < START_BUFFERS; k++)
    {
        sw += beep_frame((int16_t *)(ring + sw), bufb / 4, rate, &phase);
    }
    ctl->sw_pos = sw;

    if (drv_ioctl(h, SND_UOP_START, 0, 0) != 0)
    {
        u_printf(16, 296, 0x00FF4040, "beep: START failed");
        drv_close(h);
        return 1;
    }

    //Горячий цикл: дозаписываем кольцо, поддерживая запас в два буфера.
    //Ни одного системного вызова на сэмпл — только разделяемая память
    uint32_t next_report = rate * 2 * 2;    //отчет раз в секунду
    while (ctl->hw_pos < total_bytes)
    {
        uint32_t hw = ctl->hw_pos;
        uint32_t ahead = sw - hw;

        if (sw < total_bytes && ahead < ring_size - 2 * bufb)
        {
            //сколько байт можно доложить сейчас
            uint32_t n = total_bytes - sw;
            uint32_t limit = (ring_size - 2 * bufb) - ahead;
            if (n > limit) n = limit;
            if (n > 0)
            {
                n &= ~3u;                    //n кратно 4 байт (стерео-кадр)
                uint32_t pos = sw % ring_size;
                if (pos + n > ring_size)     //не рвать кадр о конец кольца
                {
                    uint32_t head = ring_size - pos;
                    beep_frame((int16_t *)(ring + pos), head / 4, rate, &phase);
                    beep_frame((int16_t *)ring, (n - head) / 4, rate, &phase);
                }
                else
                {
                    beep_frame((int16_t *)(ring + pos), n / 4, rate, &phase);
                }
                sw += n;
                ctl->sw_pos = sw;            //сначала данные, потом указатель
            }
        }

        if (hw >= next_report)
        {
            u_printf(16, 296, 0x00FFFF00,
                     "beep: played %d%% (hw=%d sw=%d underruns=%d)   ",
                     (int)(hw * 100 / total_bytes), hw, sw, ctl->underruns);
            next_report += rate * 2 * 2;
        }
        yield();
    }

    drv_ioctl(h, SND_UOP_STOP, 0, 0);
    u_printf(16, 328, 0x0000FF00,
             "beep: done. underruns=%d overruns=%d", ctl->underruns, ctl->overruns);

    drv_close(h);
    return 0;
}
