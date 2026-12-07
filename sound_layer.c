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


//sound_layer.c — реестр звуковых драйверов (Ring 0)
//ABI драйверов описан в drivers/include_drivers/driver_sound_layer.h
//
//Единственные обязанности слоя:
//  1. реестр snd_driver_t с внедрением ядерного рантайма (kmalloc/yield/
//     DMA-память/printf) и автопереключением активного драйвера по priority;
//  2. публикация активного драйвера в реестре менеджера drv_user.c под
//     алиасом "sound" — Ring 3 подключается через drv_open("sound"),
//     не зная, какое железо под ним (AC97, SB16, ...). Драйверы, не
//     отдающие user_api, в Ring 3 не попадают.
//
//Проходных snd_pcm_*/snd_mixer_* функций в слое больше нет: под ioctl-
//моделью (drv_user.c) ядро не является клиентом звука, а Ring 3 работает
//с драйвером напрямую через универсальные SND_UOP_* (см. userspace/
//include/uaudio.h). Операции pcm/mixer в snd_driver_t остаются как
//ядро-ABI на будущее (kernel-side потребители — kconsole-тесты и т.п.).
//Фолбэка-драйвера (как fbdrv у графики) пока нет: пока ни один звуковой
//драйвер не загружен, алиас "sound" не существует и drv_open("sound")
//честно возвращает DRV_ERR_NOTFOUND.

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "drivers/include_drivers/driver_sound_layer.h"
#include "include-kernel/sound_layer.h"
#include "drivers/include_drivers/drv_format.h"
#include "include-kernel/kernel_heap.h"
#include "include-kernel/isr.h"
#include "include-kernel/lib.h"
#include "include-kernel/kconsole.h"
#include "include-kernel/use_drivers.h"
#include "include-kernel/drv_user.h"

//реестр драйверов
#define SND_DRIVERS_MAX 8

static snd_driver_t *snd_registry[SND_DRIVERS_MAX];
static uint32_t snd_driver_count = 0;
static snd_driver_t *snd_active = 0;
static int snd_initialized = 0;

//Тики ядра (PIT 100 Гц) для драйверов — как kernel_get_ticks в usb-api
static uint32_t snd_layer_get_ticks(void)
{
    return tick_count;
}

//Внедрение ядерного рантайма

static void snd_inject_runtime(snd_driver_t *drv)
{
    if (!drv->malloc_ptr)    drv->malloc_ptr    = kmalloc;
    if (!drv->free_ptr)      drv->free_ptr      = kfree;
    if (!drv->yield_ptr)     drv->yield_ptr     = sys_yield;
    if (!drv->get_ticks_ptr) drv->get_ticks_ptr = snd_layer_get_ticks;
    //DMA-память: тот же путь, что и у USB-стека (uncached + wbinvd)
    if (!drv->dma_alloc_ptr) drv->dma_alloc_ptr = kernel_usb_dma_alloc;
    if (!drv->dma_free_ptr)  drv->dma_free_ptr  = kernel_usb_dma_free;
    if (!drv->printf_ptr)    drv->printf_ptr    = kprintf;
}

//Публикация активного драйвера под алиасом "sound" в реестре менеджера.
//Повторная регистрация того же имени обновляет запись (drv_user.c),
//поэтому смена активного драйвера просто переопределяет алиас.
//Драйвер без user_api алиас снимает: универсального Ring 3-интерфейса нет.
static void sound_layer_publish_active(void)
{
    if (snd_active && snd_active->user_api)
        drv_user_register(SND_ACTIVE_NAME, DESCR_SOUND_DRIVER, snd_active->user_api);
    else
        drv_user_unregister(SND_ACTIVE_NAME);
}

//реестр драйверов

int sound_layer_register_driver(snd_driver_t *drv)
{
    //драйвер без pcm/mixer допустим, если отдаёт Ring 3 интерфейс
    if (!drv || (!drv->pcm && !drv->mixer && !drv->user_api)) return SND_ERR_BADARG;
    if (drv->version != SND_LAYER_ABI_VERSION)
    {
        if (drv->printf_ptr)
            drv->printf_ptr("SND: driver '%s' rejected, ABI %d != %d\n",
                            drv->name, (int)drv->version, SND_LAYER_ABI_VERSION);
        return SND_ERR_BADARG;
    }
    for (uint32_t i = 0; i < snd_driver_count; i++)
        if (snd_registry[i] == drv) return SND_ERR_BUSY;
    if (snd_driver_count >= SND_DRIVERS_MAX) return SND_ERR_NOMEM;

    snd_inject_runtime(drv);
    snd_registry[snd_driver_count++] = drv;

    //Драйвер с пользовательским ioctl-интерфейсом появляется в реестре
    //менеджера драйверов (drv_user.c) под своим именем: Ring 3 может
    //открыть конкретное железо через SYS_DRV_OPEN(drv->name)
    if (drv->user_api)
        drv_user_register(drv->name, DESCR_SOUND_DRIVER, drv->user_api);

    //автопереключение: нет активного или новый не менее приоритетный —
    //заодно переопределяем алиас "sound"
    if (!snd_active || drv->priority >= snd_active->priority)
    {
        snd_active = drv;
        sound_layer_publish_active();
    }
    return SND_OK;
}

int sound_layer_unregister_driver(const char *name)
{
    for (uint32_t i = 0; i < snd_driver_count; i++)
    {
        if (strcmp(snd_registry[i]->name, name) == 0)
        {
            for (uint32_t j = i; j + 1 < snd_driver_count; j++)
                snd_registry[j] = snd_registry[j + 1];
            snd_driver_count--;
            //пересчёт активного: старший по priority из оставшихся
            snd_active = 0;
            for (uint32_t k = 0; k < snd_driver_count; k++)
                if (!snd_active || snd_registry[k]->priority > snd_active->priority)
                    snd_active = snd_registry[k];
            //и из реестра Ring 3 тоже (имя + алиас активного)
            drv_user_unregister(name);
            sound_layer_publish_active();
            return SND_OK;
        }
    }
    return SND_ERR_NOTFOUND;
}

int sound_layer_activate_driver(const char *name)
{
    for (uint32_t i = 0; i < snd_driver_count; i++)
    {
        if (strcmp(snd_registry[i]->name, name) == 0)
        {
            snd_active = snd_registry[i];
            sound_layer_publish_active();
            return SND_OK;
        }
    }
    return SND_ERR_NOTFOUND;
}

snd_driver_t *sound_layer_get_active(void)
{
    return snd_active;
}
uint32_t sound_layer_get_driver_count(void)
{
    return snd_driver_count;
}

//Инициализация слоя

void init_sound_layer(void)
{
    if (snd_initialized) return;
    snd_initialized = 1;
    //Звуковых fallback-драйверов в ядре нет; пока драйвер не зарегистрирован,
    //алиас "sound" не существует и drv_open("sound") вернёт DRV_ERR_NOTFOUND
}
