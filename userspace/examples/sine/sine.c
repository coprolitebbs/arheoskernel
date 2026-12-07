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

//sine.c — демонстрация общей аудио-библиотеки (userspace/lib/uaudio.c).
//
//Программа НЕ знает, какое железо под ней: подключение через
//drv_open("sound") (алиас активного драйвера), операции — универсальные
//SND_UOP_*. На машине с AC97 это AC97, на машине со SB16 будет SB16 —
//код программы не меняется. Противоположность beep.c, который работает
//с драйвером по имени ("ac97") и показывает ioctl-схему напрямую.
//
//Сигнал: 440 Гц, треугольник, 3 секунды, стерео S16_LE, целочисленная
//арифметика (без FPU и 64-битного деления). Пробуем 44.1 кГц (VRA-кодек),
//при отказе откатываемся на 48 кГц.

#include "../../include/ustd.h"
#include "../../include/udrv.h"
#include "../../include/uaudio.h"

#define FREQ_HZ     440u
#define SECONDS     3u
#define AMPLITUDE   12000        //~ -14 dBFS
#define GEN_FRAMES  256          //генерируем кусками по 256 кадров

//step = FREQ * (2^32 / rate) — целочисленное приближение фазового шага
#define PHASE_STEP(rate) (FREQ_HZ * (0xFFFFFFFFu / (rate)))

static uint32_t sine_frame(int16_t *out, uint32_t frames, uint32_t *phase,
                           uint32_t step)
{
    //Генерируем frames стерео-кадров треугольной волны; возврат — число
    //записанных БАЙТ (frames * 2 канала * 2 байта)
    for (uint32_t i = 0; i < frames; i++)
    {
        uint32_t p16 = (*phase >> 16) & 0xFFFFu;
        int32_t v;
        if (p16 < 0x8000u) v = (int32_t)(p16 - 0x4000u);      //-0x4000..0x3FFF
        else               v = (int32_t)(0xC000u - p16);      //+0x3FFF..-0x4000
        v = v * (int32_t)AMPLITUDE / 0x4000;
        *phase += step;
        int16_t s = (int16_t)v;
        out[i * 2 + 0] = s;
        out[i * 2 + 1] = s;
    }
    return frames * 2 * 2;
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;

    u_printf(16, 200, 0x00FFFF00, "sine: searching audio driver...");
    if (audio_init() != 0)
    {
        u_printf(16, 232, 0x00FF4040,
                 "sine: no audio driver (drv_open(\"sound\") failed)");
        return 1;
    }

    snd_uctl_t *ctl = audio_ctl();
    u_printf(16, 232, 0x00FFFF00,
             "sine: ring=%d bytes, buf=%d x%d, %d ch",
             ctl->ring_bytes, ctl->buf_bytes, ctl->nbufs, ctl->channels);

    //44.1 кГц стерео; если кодек не умеет VRA — откат на 48 кГц
    uint32_t rate = 44100;
    if (audio_configure(rate, 2, SND_FMT_S16_LE) != 0)
    {
        rate = 48000;
        if (audio_configure(rate, 2, SND_FMT_S16_LE) != 0)
        {
            u_printf(16, 264, 0x00FF4040, "sine: configure failed");
            audio_shutdown();
            return 1;
        }
    }
    u_printf(16, 264, 0x00FFFF00, "sine: configured %d Hz, master volume 80", rate);

    audio_volume(SND_MIX_CH_MASTER, 80, 80);

    //Генерация и воспроизведение: audio_play сама режет данные на куски,
    //копирует в кольцо и двигает sw_pos. Сначала прелоад — четыре буфера,
    //чтобы DMA стартовал с запасом, затем START и дозапись на ходу.
    uint32_t step  = PHASE_STEP(rate);
    uint32_t phase = 0;
    uint32_t total = rate * audio_frame_bytes() * SECONDS;
    uint32_t done  = 0;
    int16_t  buf[GEN_FRAMES * 2];

    uint32_t preload = ctl->buf_bytes * 4;
    while (done < total)
    {
        uint32_t frames = (total - done) / audio_frame_bytes();
        if (frames > GEN_FRAMES) frames = GEN_FRAMES;
        uint32_t n = sine_frame(buf, frames, &phase, step);
        audio_play(buf, n);
        done += n;
        if (done >= preload && ctl->state == SND_UST_STOPPED)
        {
            if (audio_start() != 0)
            {
                u_printf(16, 296, 0x00FF4040, "sine: START failed");
                audio_shutdown();
                return 1;
            }
        }
    }

    audio_drain();
    audio_stop();

    u_printf(16, 296, 0x0000FF00, "sine: done. underruns=%d overruns=%d",
             ctl->underruns, ctl->overruns);

    audio_shutdown();
    return 0;
}
