/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/* Bus-agnostic dispatcher. Holds RX cb registration; forwards _init/_deinit
 * /_tx to the single compiled-in bus backend. */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "eh_host_port.h"
#include "eh_host_port_master_config.h"
#include "eh_host_port_transport_defaults.h"
#include "eh_common_interface.h"
#include "eh_common_header.h"
#include "eh_host_mcu_transport.h"
#include "eh_host_mcu_transport_priv.h"
#include "eh_host_bus.h"
#include "eh_host_mcu_transport_channels.h"
#include "eh_host_mcu_transport_init_event.h"
#include "eh_host_mcu_transport_send_caps.h"
#include "eh_host_mcu_transport_state.h"
#if EH_HOST_AUTO_FEAT_INIT
#include "eh_host_auto_init.h"
#endif
#include "eh_host_port_task.h"
#include "eh_host_raw_tp_stats.h"
#include "eh_host_pkt_stats.h"
#include "esp_log.h"

#if EH_HOST_AUTO_FEAT_INIT
/* Once per bring-up; cleared in eh_host_mcu_transport_deinit() so a reinit
 * re-runs feature auto-init. */
static int s_auto_init_started;

/* M5tabOS: a tarefa de auto-init e JOINAVEL (era "detached", solta): o deinit
 * espera ela terminar antes de desmontar as features que ela ainda usa
 * (eh_host_mcu_transport_auto_init_join, chamada pelo eh_host_deinit). Quem
 * religa espera o fim por eh_host_mcu_transport_auto_init_wait. Ver
 * M5TABOS_MUDANCAS.md, mudanca 6. */
static eh_host_port_task_t *s_auto_init_task;
static volatile int         s_auto_init_done;   /* a desta subida terminou */
static void * volatile      s_auto_init_self;   /* id da tarefa enquanto roda */
/* Porta fechada: o transporte esta descendo e um INIT atrasado nao pode mais
 * criar a tarefa (ela rodaria sem dono, com o RPC ja desmontado). Fecha no
 * deinit e abre no comeco do init, sempre com s_mtx (declarado mais abaixo). */
static int                  s_auto_init_fechado;

static void auto_init_features_task(void *arg)
{
    (void)arg;
    s_auto_init_self = eh_host_port_task_self();
    eh_host_auto_init_features();
    s_auto_init_self = NULL;
    s_auto_init_done = 1;
}
#endif

/* esp_priv_event header bytes [0]=event_type [1]=event_len. */
#define EH_PRIV_EVENT_INIT          0x22u
#define EH_PRIV_EVENT_INIT_LEGACY   0x00u

/* Mutex serialises s_rx + s_inited; RX cb invoked outside lock. */
static eh_host_port_mutex_t *s_mtx;
static struct {
    eh_host_mcu_transport_rx_cb_t cb;
    void *ctx;
} s_rx = { NULL, NULL };
static int s_inited;
static struct {
    uint8_t  *data;
    size_t    len;
} s_serial_rx;

static void ensure_mtx(void)
{
    if (!s_mtx) {
        s_mtx = eh_host_port_mutex_create();
    }
}

int eh_host_mcu_transport_register_rx(
    void (*cb)(const uint8_t *buf, size_t len, void *ctx), void *ctx)
{
    ensure_mtx();
    /* NULL cb clears the registration. */
    eh_host_port_mutex_lock(s_mtx);
    s_rx.cb  = cb;
    s_rx.ctx = ctx;
    eh_host_port_mutex_unlock(s_mtx);
    return 0;
}

void eh_host_mcu_transport_priv_dispatch_rx(const uint8_t *buf, size_t len)
{
    if (!buf || !len) {
        return;
    }
    ensure_mtx();
    /* Snapshot under lock, invoke outside to avoid re-entrant deadlock. */
    eh_host_port_mutex_lock(s_mtx);
    eh_host_mcu_transport_rx_cb_t cb = s_rx.cb;
    void *ctx = s_rx.ctx;
    eh_host_port_mutex_unlock(s_mtx);
    if (cb) {
        cb(buf, len, ctx);
    } else {
        ESP_LOGW("eh_dispatch", "rx-drop: no priv consumer, %u bytes", (unsigned int)len);
    }
}

void eh_host_mcu_transport_channel_rx(uint8_t if_type, uint8_t flags, uint8_t *copy, uint16_t len)
{
    if ((flags & FLAG_WAKEUP_PKT) && len < 1500) {
        ESP_LOGW("eh_dispatch", "Host wakeup triggered, if_type: %u, len: %u",
                    (unsigned int)if_type, (unsigned int)len);
    }
    eh_host_channel_t *chan = eh_host_transport_get_channel(if_type);
    if (!chan || !chan->rx) {
        free(copy);
        return;
    }
    (void)chan->rx(chan->api_chan, copy, copy, len);
}

void eh_host_mcu_transport_dispatch_frame(const interface_buffer_handle_t *h)
{
    if (!h || !h->payload || !h->payload_len) return;

    /* Wi-Fi first: most of the traffic. */
    if (h->if_type == ESP_STA_IF || h->if_type == ESP_AP_IF) {
        eh_host_channel_t *chan = eh_host_transport_get_channel(h->if_type);
        if (chan && chan->rx) {
            /* Copy: channel_rx may retain past return; bus frees DMA sync. */
            uint8_t *copy = (uint8_t *)malloc(h->payload_len);
            if (copy) {
                memcpy(copy, h->payload, h->payload_len);
                eh_host_mcu_transport_channel_rx(h->if_type, h->flags, copy, h->payload_len);
            }
            return;
        }
    }

    if ((h->flags & FLAG_WAKEUP_PKT) && h->payload_len < 1500) {
        ESP_LOGW("eh_dispatch", "Host wakeup triggered, if_type: %u, len: %u",
                    (unsigned int)h->if_type, (unsigned int)h->payload_len);
    }

    if (h->if_type == ESP_PRIV_IF && h->payload_len >= 2) {
        uint8_t event_type = h->payload[0];
        uint8_t event_len  = h->payload[1];
        if ((event_type == EH_PRIV_EVENT_INIT ||
             event_type == EH_PRIV_EVENT_INIT_LEGACY) &&
            (uint16_t)event_len + 2u <= h->payload_len) {
            int prc = eh_host_mcu_transport_process_init_event(
                &h->payload[2], event_len);
            if (prc == 0) {
                uint8_t chip_id = eh_host_mcu_transport_get_chip_id();
                eh_host_port_transport_check_max_freq(chip_id);

                /* Order: flip -> send -> delayed_init. Flip MUST precede send. */
                eh_host_mcu_transport_state_set(EH_HOST_MCU_TRANSPORT_TX_ACTIVE);

                uint8_t caps_pkt[EH_HOST_CAPS_PKT_MAX_SIZE];
                int n = eh_host_transport_build_host_caps_pkt(
                            caps_pkt, sizeof(caps_pkt),
                            0, chip_id, (uint8_t)EH_HOST_PORT_TEST_RAW_TP_DIR,
                            (uint8_t)EH_HOST_PORT_WIFI_TX_DATA_THROTTLE_LOW_THRESHOLD,
                            (uint8_t)EH_HOST_PORT_WIFI_TX_DATA_THROTTLE_HIGH_THRESHOLD);
                if (n > 0) {
                    eh_host_transport_tx(ESP_PRIV_IF, 0,
                                                caps_pkt, (uint16_t)n, 0);
                }
#if EH_HOST_AUTO_FEAT_INIT
                /* Worker; running inline self-deadlocks against our own RX task. */
                /* M5tabOS: decide e cria com s_mtx, para nao cruzar com o
                 * deinit (porta fechada, bandeiras zeradas depois do join). */
                ensure_mtx();
                eh_host_port_mutex_lock(s_mtx);
                if (!s_auto_init_fechado && !s_auto_init_started &&
                    eh_host_auto_init_count() > 0) {
                    /* "terminou" zera ANTES de "comecou": quem espera nunca
                     * le comecou=1 com o terminou=1 da subida anterior. */
                    s_auto_init_done = 0;
                    s_auto_init_started = 1;

                    /* M5tabOS: joinavel (era detached); ver s_auto_init_task. */
                    eh_host_port_task_create_cfg_t cfg = {
                        .fn = auto_init_features_task,
                        .stack_bytes = EH_HOST_DEFLT_TASK_STACK_BYTES,
                        .priority = EH_HOST_DEFLT_TASK_PRIORITY,
                        .name = "eh_auto_init",
                        .flags = 0,
                    };
                    if (eh_host_port_task_create(&cfg, &s_auto_init_task) != EH_HOST_PORT_OK) {
                        ESP_LOGE("eh_dispatch", "auto-init task spawn failed");
                        s_auto_init_task = NULL;
                        s_auto_init_started = 0;
                    }
                }
                eh_host_port_mutex_unlock(s_mtx);
#endif
            }
            return;
        }
    }

    if (h->if_type == ESP_SERIAL_IF) {
        size_t new_len = s_serial_rx.len + h->payload_len;
        uint8_t *new_buf = (uint8_t *)realloc(s_serial_rx.data, new_len);
        if (!new_buf) {
            ESP_LOGE("eh_dispatch", "serial_rx: realloc failed (%u bytes)", (unsigned int)new_len);
            free(s_serial_rx.data);
            s_serial_rx.data = NULL;
            s_serial_rx.len = 0;
            return;
        }
        s_serial_rx.data = new_buf;
        memcpy(s_serial_rx.data + s_serial_rx.len, h->payload, h->payload_len);
        s_serial_rx.len = new_len;

        if (h->flags & MORE_FRAGMENT) {
            return;
        }

        if (s_serial_rx.len > UINT16_MAX) {
            ESP_LOGE("eh_dispatch", "serial_rx: reassembled msg too large (%u bytes)",
                        (unsigned int)s_serial_rx.len);
            free(s_serial_rx.data);
            s_serial_rx.data = NULL;
            s_serial_rx.len = 0;
            return;
        }

        eh_host_mcu_transport_priv_dispatch_rx(s_serial_rx.data, s_serial_rx.len);
        free(s_serial_rx.data);
        s_serial_rx.data = NULL;
        s_serial_rx.len = 0;
        return;
    }

    if (h->if_type == ESP_TEST_IF) {
        eh_host_raw_tp_update_rx_len(h->payload, h->payload_len);
        return;
    }

    if (h->if_type == ESP_AUX_IF) {
        eh_host_transport_aux_rx(h->pkt_type, h->payload, h->payload_len);
        return;
    }

    /* The priv dispatcher reads any payload as an msg_id: give it PRIV only. */
    if (h->if_type != ESP_PRIV_IF) {
        ESP_LOGW("eh_dispatch", "rx-drop: no channel for if_type=%u len=%u flags=0x%x",
                 (unsigned int)h->if_type, (unsigned int)h->payload_len,
                 (unsigned int)h->flags);
        return;
    }

    eh_host_mcu_transport_priv_dispatch_rx(h->payload, h->payload_len);
}

int eh_host_mcu_transport_init(void)
{
    ensure_mtx();
    eh_host_port_mutex_lock(s_mtx);
    if (s_inited) {
        eh_host_port_mutex_unlock(s_mtx);
        return 0;
    }
#if EH_HOST_AUTO_FEAT_INIT
    /* M5tabOS: abre a porta antes do bus_init, porque o INIT do C6 pode
     * chegar antes de s_inited virar 1. */
    s_auto_init_fechado = 0;
#endif
    eh_host_port_mutex_unlock(s_mtx);

    /* Bus init outside the mutex — backends may block on peripheral probes. */
    ESP_LOGI("eh_mcu_transport", "transport_init: probing bus backend");
    int rc = eh_host_bus_init();
    if (rc != 0) {
        ESP_LOGE("eh_mcu_transport", "transport_init: bus_init failed rc=%d", rc);
        return rc;
    }
    ESP_LOGI("eh_mcu_transport", "transport_init: bus backend up");
    eh_host_port_mutex_lock(s_mtx);
    s_inited = 1;
    eh_host_port_mutex_unlock(s_mtx);
    eh_host_pkt_stats_init();
    return 0;
}

int eh_host_mcu_transport_deinit(void)
{
    eh_host_raw_tp_deinit();
    eh_host_pkt_stats_deinit();

    ensure_mtx();
    eh_host_port_mutex_lock(s_mtx);
    if (!s_inited) {
        eh_host_port_mutex_unlock(s_mtx);
        return 0;
    }
    /* Flip flag + clear RX reg first; tear down bus outside the lock. */
    s_inited = 0;
    s_rx.cb  = NULL;
    s_rx.ctx = NULL;
#if EH_HOST_AUTO_FEAT_INIT
    /* Re-arm auto-init so the next INIT event re-spawns feature init; without
     * this the second bring-up skips it and CP async events go unhandled. */
    /* M5tabOS: fecha a porta agora; as bandeiras so zeram depois do join,
     * senao a tarefa terminando nessa janela gravaria done=1 por cima.
     * (O eh_host_auto_init_rearm da 3.1.0 vai junto, depois do join.) */
    s_auto_init_fechado = 1;
#endif
    eh_host_port_mutex_unlock(s_mtx);
    /* M5tabOS: se alguem desce o transporte sem o eh_host_deinit (que ja fez o
     * join), a tarefa de auto-init nao fica sem dono. */
    eh_host_mcu_transport_auto_init_join();
#if EH_HOST_AUTO_FEAT_INIT
    eh_host_port_mutex_lock(s_mtx);
    s_auto_init_started = 0;
    s_auto_init_done = 0;
    eh_host_auto_init_rearm();   /* 3.1.0: rearma o "auto-init feito" para a proxima subida */
    eh_host_port_mutex_unlock(s_mtx);
#endif
    eh_host_mcu_transport_state_set(EH_HOST_MCU_TRANSPORT_INACTIVE);
    return eh_host_bus_deinit();
}

int eh_host_mcu_transport_tx(interface_buffer_handle_t *bh)
{
    if (!bh) {
        return -1;
    }
    ensure_mtx();
    eh_host_port_mutex_lock(s_mtx);
    int inited = s_inited;
    eh_host_port_mutex_unlock(s_mtx);
    if (!inited) {
        /* Honour bus-tx contract on the not-inited error path. */
        if (bh->free_buf_handle) {
            bh->free_buf_handle(bh->priv_buffer_handle);
        }
        return -1;
    }
    return eh_host_bus_tx(bh);
}

int eh_host_mcu_transport_inform_slave_ps_enter(void)
{
    ensure_mtx();
    eh_host_port_mutex_lock(s_mtx);
    int inited = s_inited;
    eh_host_port_mutex_unlock(s_mtx);
    if (!inited) {
        return -ENOSYS;
    }
    return eh_host_bus_inform_slave_ps_enter();
}

/* M5tabOS: ver eh_host_mcu_transport.h. So o barramento SDIO tem leitura que
 * precise parar antes de zerar o controlador. */
int eh_host_mcu_transport_stop_rx(void)
{
#if EH_HOST_TRANSPORT_BUS_SDIO
    return eh_host_bus_stop_rx();
#else
    return 0;
#endif
}

/* M5tabOS (mudanca 10): ver eh_host_mcu_transport.h. Fora do SDIO nao ha o que ler. */
int eh_host_mcu_transport_ler_rastreio(uint8_t *buf, uint16_t n)
{
#if EH_HOST_TRANSPORT_BUS_SDIO
    return eh_host_bus_ler_rastreio(buf, n);
#else
    (void)buf; (void)n;
    return -ENOSYS;
#endif
}

/* M5tabOS: a tarefa de auto-init (ver s_auto_init_task). */
int eh_host_mcu_transport_auto_init_join(void)
{
#if EH_HOST_AUTO_FEAT_INIT
    eh_host_port_task_t *t = s_auto_init_task;
    if (t) {
        s_auto_init_task = NULL;
        eh_host_port_task_join(t);
        eh_host_port_task_destroy(t);
    }
#endif
    return 0;
}

int eh_host_mcu_transport_auto_init_wait(uint32_t timeout_ms)
{
#if EH_HOST_AUTO_FEAT_INIT
    if (eh_host_auto_init_count() == 0) {
        return 0;
    }
    /* Espera a desta subida COMECAR (ela nasce com o INIT do C6) e terminar. */
    uint32_t esperou = 0;
    while (!(s_auto_init_started && s_auto_init_done)) {
        if (esperou >= timeout_ms) {
            return -ETIMEDOUT;
        }
        eh_host_port_task_delay_ms(10);
        esperou += 10;
    }
#else
    (void)timeout_ms;
#endif
    return 0;
}

bool eh_host_mcu_transport_auto_init_busy(void)
{
#if EH_HOST_AUTO_FEAT_INIT
    return s_auto_init_started && !s_auto_init_done;
#else
    return false;
#endif
}

bool eh_host_mcu_transport_in_auto_init(void)
{
#if EH_HOST_AUTO_FEAT_INIT
    void *eu = s_auto_init_self;
    return eu && eu == eh_host_port_task_self();
#else
    return false;
#endif
}

int eh_host_mcu_transport_inform_slave_ps_exit(void)
{
    ensure_mtx();
    eh_host_port_mutex_lock(s_mtx);
    int inited = s_inited;
    eh_host_port_mutex_unlock(s_mtx);
    if (!inited) {
        return -ENOSYS;
    }
    return eh_host_bus_inform_slave_ps_exit();
}

/* Pre-init returns 0 rather than forward to untrusted backend. */
int eh_host_mcu_transport_is_tx_ready(void)
{
    ensure_mtx();
    eh_host_port_mutex_lock(s_mtx);
    int inited = s_inited;
    eh_host_port_mutex_unlock(s_mtx);
    if (!inited) {
        return 0;
    }
    return eh_host_bus_is_tx_ready();
}
