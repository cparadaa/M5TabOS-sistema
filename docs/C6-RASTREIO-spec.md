# C6-RASTREIO — especificação (só medir, sem mudar comportamento)

Origem: consultor-opus, 08/12/2026 (HISTORICO_CONTA1 entrada 45). Linhas = base 452588e (conferir).

**Problema:** às vezes, ao acordar o C6, ele responde no SDIO mas não manda o INIT do esp_hosted; o P4
espera 5 s ("bring-up timed out"), declara FALHOU e reinicia o C6 pelo pino.

**Suspeita principal (a provar):** no modo SW_AGGR (`c6/sdkconfig` `CONFIG_EH_TRANSPORT_CP_SDIO_MODE_SW_AGGR=y`)
o `send_task` (`coprocessor/eh_cp_transport/src/eh_cp_transport_sdio.c:~362`) envia por `sdio_tx_locked`
(`:~358`), que pega `s_sdio_tx_mtx` (`:~163`) e bloqueia em `sdio_slave_transmit` até o host ler. No
DORMIR, `sdio_deinit` (`:~1090`) faz `vTaskDelete(send_task)` (`:~1100-1106`) sem ver se ele segura a
trava. O FreeRTOS não solta mutex de tarefa apagada; só o modo STREAM recria a trava (`:~1158`). No
acordar seguinte `generate_startup_event` → `sdio_tx_locked` (`:~850`) espera para sempre: o INIT nunca sai.

O rastreio diz sim/não (campos `dono_trava` e `orfas`) ou mostra o passo onde parou.

## 1. Registradores (sem colisão)

C6: `sdio_slave_write_reg(pos, val)` (IDF 5.5.5 `esp_driver_sdio/include/driver/sdio_slave.h`) aceita 0-11,
14-15, 18-19, 24-27 e 32-63. W7 (28-31) é do esp_hosted. **Posições 32-39 = W8/W9 = endereços 0x9C-0xA3 no
host** (`ESP_SLAVE_SCRATCH_REG_8`/`_9`; mapa em `hal/esp32c6/include/hal/sdio_slave_ll.h`). Ninguém usa W8-W15.
Os registradores ZERAM a cada montagem do escravo, no reset pelo pino e no restart: o C6 guarda em RAM e
regrava os 8 bytes a cada marca; o P4 lê ANTES de desmontar e antes do reset.

| pos | end. P4 | campo | valor |
|---|---|---|---|
| 32 | 0x9C | passo | tabela abaixo |
| 33 | 0x9D | ciclo | montagens do escravo desde o boot do C6 (mod 256) |
| 34 | 0x9E | init_ret | 0xFF não enviado; 0 ok; 1 falhou |
| 35 | 0x9F | dono_trava | na espera do INIT: 0 livre, 1 send_task atual, 2 outra (órfã), 0xFF não medido |
| 36 | 0xA0 | orfas | vezes que `sdio_deinit` apagou o send_task com a trava na mão (para em 255) |
| 37 | 0xA1 | eventos | desde a montagem: 0x01 PS_OFF, 0x02 OPEN, 0x04 CLOSE, 0x08 PS_ON, 0x10 ESP_RESET, 0x20 give do host_reset_sem falhou, 0x40 OPEN sem host_reset_sem |
| 38 | 0xA2 | assinatura | 0xA5 |
| 39 | 0xA3 | inits_ok | INITs enviados ok desde o boot do C6 (mod 256) |

Passos: 0 NENHUM; 1 ESCRAVO_MONTADO (`sdio_init`, depois de `sdio_slave_start` ok); 2 PS_OFF
(`eh_cp_core.c` event_handler `ESP_POWER_SAVE_OFF` ~811); 3 OPEN_DATA_PATH (case `ESP_OPEN_DATA_PATH` ~758,
ramo `if (if_handle)`); 4 OPEN_ADIADO (ramo else, `datapath_open_pending` ~775); 5 RESET_TASK_ACORDOU
(`host_reset_task` depois do `xSemaphoreTake` ~914-917); 6 FEATURES_OK (depois do `xEventGroupWaitBits`
~925-926); 7 INIT_MONTADO (`generate_startup_event` antes do envio ~849); 8 ESPERA_TRAVA; 9 TRANSMITINDO;
10 INIT_ENVIADO. Passos 2-4 só sobem (`if (passo < p)`); 5-10 sempre gravam.

## 2. Lado C6 (mudança 10 do esp_hosted)

### 2a. `eh_cp_transport_sdio.c` (perto de ~147)
```c
/* M5tabOS (mudanca 10): RASTREIO. Guarda em RAM e regrava W8-W9 (pos 32-39) a cada marca:
 * o P4 le por CMD52 quando o ACORDAR falha. Numeros espelhados em compartilhado/tab5_c6.h (C6_RAST_*). */
#define RAST_POS0 32
enum { RAST_PASSO, RAST_CICLO, RAST_INIT_RET, RAST_DONO, RAST_ORFAS, RAST_EVENTOS, RAST_ASSIN, RAST_INITS_OK, RAST_N };
static uint8_t s_rast[RAST_N];
static volatile bool s_rast_escravo_ok;          /* so grava com o escravo montado */

static void rast_gravar(void)
{
	if (!s_rast_escravo_ok) return;
	for (int i = 0; i < RAST_N; i++) sdio_slave_write_reg(RAST_POS0 + i, s_rast[i]);
}
void eh_cp_sdio_rastreio(uint8_t passo)          { s_rast[RAST_PASSO] = passo; rast_gravar(); }
void eh_cp_sdio_rastreio_evento(uint8_t bits, uint8_t passo_min)
{
	s_rast[RAST_EVENTOS] |= bits;
	if (s_rast[RAST_PASSO] < passo_min) s_rast[RAST_PASSO] = passo_min;
	rast_gravar();
}
```
- `sdio_init`, logo depois de `sdio_slave_start` dar certo: `s_rast[RAST_CICLO]++`, EVENTOS=0, INIT_RET=0xFF,
  DONO=0xFF, ASSIN=0xA5, `s_rast_escravo_ok = true;`, `eh_cp_sdio_rastreio(1)`.
- `sdio_deinit`, logo depois de `if_handle_g.state = DEINIT;`: `s_rast_escravo_ok = false;`. Dentro do
  `if (send_task_handle)`, ANTES do `vTaskDelete(h)`:
  `if (s_sdio_tx_mtx && xSemaphoreGetMutexHolder(s_sdio_tx_mtx) == h && s_rast[RAST_ORFAS] < 255) s_rast[RAST_ORFAS]++;`
- `event_cb` (~856), ramo `ESP_RESET`: `eh_cp_sdio_rastreio_evento(0x10, 0)` antes de `sdio_reset`.
- `generate_startup_event`: trocar SÓ a chamada `sdio_tx_locked(...)` do INIT (~850) pelo mesmo código aberto:
```c
	eh_cp_sdio_rastreio(7);
	{
		TaskHandle_t dono = s_sdio_tx_mtx ? xSemaphoreGetMutexHolder(s_sdio_tx_mtx) : NULL;
		/* so compara o ponteiro: o dono pode ser uma tarefa ja apagada */
		s_rast[RAST_DONO] = !dono ? 0 : (dono == send_task_handle ? 1 : 2);
	}
	eh_cp_sdio_rastreio(8);
	if (s_sdio_tx_mtx) xSemaphoreTake(s_sdio_tx_mtx, portMAX_DELAY);
	eh_cp_sdio_rastreio(9);
	esp_err_t tx = sdio_slave_transmit(buf_handle.payload, buf_handle.payload_len);
	if (s_sdio_tx_mtx) xSemaphoreGive(s_sdio_tx_mtx);
	s_rast[RAST_INIT_RET] = (tx == ESP_OK) ? 0 : 1;
	if (tx == ESP_OK) s_rast[RAST_INITS_OK]++;
	eh_cp_sdio_rastreio(10);
	if (tx != ESP_OK)
		ESP_LOGE(TAG, "startup event transmit failed");
```
(Conferir que é exatamente o que `sdio_tx_locked` faz hoje — mesmos argumentos, mesmo tratamento de erro.)

### 2b. `eh_cp_core.c`
No topo:
```c
#if CONFIG_EH_TRANSPORT_CP_SDIO   /* M5tabOS (mudanca 10): rastreio, em eh_cp_transport_sdio.c */
void eh_cp_sdio_rastreio(uint8_t passo);
void eh_cp_sdio_rastreio_evento(uint8_t bits, uint8_t passo_min);
#else
#define eh_cp_sdio_rastreio(p)          ((void)0)
#define eh_cp_sdio_rastreio_evento(b,p) ((void)0)
#endif
```
(Conferir o nome real do Kconfig do transporte SDIO do C6.) Marcas no `event_handler` (roda na ISR do
escravo, que não é IRAM — `sdio_slave.c` flags 0):
- OPEN ramo `if (if_handle)`: `eh_cp_sdio_rastreio_evento(0x02, 3)`; no `if (host_reset_sem)`, se o
  `xSemaphoreGive...` não der pdTRUE: `eh_cp_sdio_rastreio_evento(0x20, 0)`; no else (sem sem):
  `eh_cp_sdio_rastreio_evento(0x40, 0)`. Ramo `datapath_open_pending`: `eh_cp_sdio_rastreio_evento(0x02, 4)`.
- CLOSE: `(0x04, 0)`; PS_ON: `(0x08, 0)`; PS_OFF: `(0x01, 2)`.
- `host_reset_task`: depois do take → `eh_cp_sdio_rastreio(5)`; depois do WaitBits → `eh_cp_sdio_rastreio(6)`.

### 2c. `compartilhado/tab5_c6.h`
Espelho para o P4: `C6_RAST_N 8`, `C6_RAST_ASSIN 0xA5`, nomes dos 11 passos e bits de evento. Comentário
"espelho de eh_cp_transport_sdio.c (mudanca 10)". NÃO subir `C6_PROTO_VERSAO`.

### 2d. `components/espressif__esp_hosted/M5TABOS_MUDANCAS.md`
Seção "Mudanca 10: rastreio do bring-up (só medição)": arquivos/linhas dos dois lados; sai quando a causa
for achada.

## 3. Lado P4

### 3a. esp_hosted host `host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c` (perto de `eh_host_bus_stop_rx`)
```c
/* M5tabOS (mudanca 10): le os registradores de rastreio do C6 (W8-W9, 0x9C..0xA3), um CMD52
 * por byte. So com o cartao iniciado (TRANSPORT_RX_ACTIVE): sem isso o C6 nao responde. */
int eh_host_bus_ler_rastreio(uint8_t *buf, uint16_t n)
{
	if (!sdio_handle || !buf || n > 8 || !is_transport_rx_ready())
		return -1;
	int res = 0;
	SDIO_DRV_LOCK();
	for (uint16_t i = 0; i < n && res == 0; i++)   /* para no 1o erro: nada de 8 prazos */
		res = eh_host_port_sdio_read_reg(sdio_handle, ESP_SLAVE_SCRATCH_REG_8 + i, &buf[i], 1, ACQUIRE_LOCK);
	SDIO_DRV_UNLOCK();
	return res;
}
```
(Conferir nomes: `is_transport_rx_ready`, `SDIO_DRV_LOCK`, `eh_host_port_sdio_read_reg`, `ACQUIRE_LOCK`;
usar o que a vizinhança usa.) Declarar em `eh_host_mcu_transport_priv.h`. Criar
`int eh_host_mcu_transport_ler_rastreio(uint8_t *buf, uint16_t n)` em `eh_host_mcu_transport_init.c` no
modelo de `eh_host_mcu_transport_stop_rx` (fora do SDIO: `-ENOSYS`), declarar em
`include/eh_host_mcu_transport.h`. Não pegar a trava do `tab5_sdmmc` na mão: o wrap do
`sdmmc_host_do_transaction` já passa por ela.

### 3b. `main/hal/tab5_c6_enlace.cpp`
- `static bool rastreio_texto(char* out, size_t tam)`: lê 8 bytes; falha → "sem leitura (o SDIO do C6 nao
  iniciou)"; assinatura ≠ 0xA5 → "sem assinatura (C6 sem rastreio): %02x x8"; normal →
  "passo=%u (%s), ciclo=%u, init_ret=%s, dono_trava=%s, orfas=%u, eventos=0x%02x [PS_OFF OPEN ...], inits_ok=%u".
- Em `subir()`, no `if (rc != 0)` do connect (~364), ANTES de `esperar_features()`/`descer_enlace()`:
  `char t[192]; rastreio_texto(t, sizeof(t)); ESP_LOGW(TAG, "c6 rastreio (%s): %s", sem_reset ? "acordar falhou" : "ligar falhou", t);`
  (O cartão ainda está iniciado: `BRINGUP_ON_TIMEOUT_NONE` só devolve -EIO.) Roda na tarefa do gerente.
- Público em `tab5_c6_enlace.hpp`: `bool tab5_c6_enlace_rastreio(char* out, size_t tam);` —
  `tab5_c6_enlace_tentar_usar()`; se falhar devolve false; senão `rastreio_texto` e `tab5_c6_enlace_soltar()`.

### 3c. Console `main/console/console_rede.cpp`, em `c_c6`
```cpp
if (argc >= 2 && eh(argv[1], "rastreio")) {
  char t[192];
  if (tab5_c6_enlace_rastreio(t, sizeof(t))) { printf("%s\n", t); }
  else { printf("%s", tr("enlace nao esta de pe: 'c6 acordar' antes\n")); }
  return;
}
```
+ `rastreio` na ajuda do `c6`; textos novos sincronizados com `ferramentas/idiomas.py` (en.po/.pot).

## 4. Riscos
- Registradores zeram: o P4 lê antes de desmontar/resetar; contadores do C6 somem no reset pelo pino.
- Custo: microssegundos por acordar; ~300-500 B de flash em cada lado; nada em IRAM.
- Mistura de versões: P4 novo + C6 velho → "sem assinatura"; protocolo não muda.
- `xSemaphoreGetMutexHolder` precisa de `INCLUDE_xSemaphoreGetMutexHolder` (o build confirma).

## 5. Compilar, gravar, testar
- C6 (fora do CI): `cd c6 && source ../ambiente.sh && idf.py build` → `c6/build/tab5_c6.bin`.
- Gravar o C6 pelo enlace (`receber Sistema tab5_c6.bin <bytes>`, blocos de 4 KB, md5, `c6 gravar sim`),
  e gravar o P4 LOGO DEPOIS (entrada 42).
- Testes: `c6 rastreio` de pé → passo=10, init_ret=0, dono_trava=livre; `c6 dormir`/`c6 acordar` → ciclo e
  inits_ok +1. `c6 teste falhar` → "sem leitura". Falha real: noite fora do cabo ou `c6 laco 2000`.
- Leitura: passo=8 + dono_trava=orfa + orfas≥1 → trava órfã CONFIRMADA (conserto em outra tarefa: o
  send_task sai sozinho sem vTaskDelete com a trava); passo=9 → o P4 não leu o INIT; passo=10 init_ret=0 →
  o P4 perdeu o INIT; passo 1/2 sem OPEN → o OPEN não chegou; passo 3 ou bit 0x20 → host_reset_task não
  acordou; passo 5 → travou esperando features.
