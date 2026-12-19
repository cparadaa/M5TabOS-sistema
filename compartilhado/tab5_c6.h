// CONTRATO entre o P4 (M5tabOS) e o firmware do C6 (pasta c6/).
//
// Mora em compartilhado/ e nao em main/ por um motivo concreto: sao DOIS
// projetos IDF, para DOIS chips, compilados separadamente. Se cada lado tiver a
// sua copia dos numeros, um dia eles discordam e o compilador nao avisa - ja
// aconteceu nesta mesma etapa, com o prazo da carencia escrito 90 num lado e
// 120 no outro. Aqui os dois incluem o MESMO arquivo.
//
// Este arquivo existe para os dois lados NAO se desencontrarem. Os numeros sao
// combinados, viajam crus pelo canal peer_data do esp_hosted, e nao ha
// negociacao nenhuma - se um lado mudar sozinho, o outro so vai ver mensagem
// desconhecida e silencio.
//
// Formato dos corpos, sempre cru - nada de protobuf. O canal ja entrega
// (msg_id, bytes, tamanho), e serializar em cima disso seria trabalho sem
// retorno quando os dois lados sao nossos.

#pragma once

#include <stdint.h>

// P4 -> C6
#define C6_MSG_HOST_VIVO    1   // sem corpo: "estou te ouvindo"
#define C6_MSG_HOST_ENVIAR  2   // 6B MAC destino + texto
#define C6_MSG_HOST_CANAL   3   // 1B canal WiFi
#define C6_MSG_HOST_ESPNOW  4   // "o WiFi ja subiu, pode ligar o ESP-NOW". Corpo: 1B C6_PROTO_VERSAO do P4
                                 // (sem corpo = P4 antigo: o C6 usa o RECEBIDO de 7 bytes, sem canal/RSSI)
#define C6_MSG_HOST_FAREJO  5   // c6_farejo_cfg_t: liga/renova/desliga o modo promiscuo
#define C6_MSG_HOST_CRU     6   // 6B MAC destino + bytes: ESP-NOW sem cabecalho nenhum, uma vez
#define C6_MSG_HOST_AJUSTE  7   // 1B chave (C6_AJ_*) + valor
#define C6_MSG_HOST_RADIO   8   // 1B sub (C6_RX_*) + config; o 8o e ULTIMO handler

// C6 -> P4
#define C6_MSG_PRONTO      10   // 6B MAC proprio + 1B canal
#define C6_MSG_RECEBIDO    11   // 6B MAC origem + 1B marca (bit0 difusao, bit1 formato Espressif) + texto
                                 // v4: 6B MAC + 1B marca + 1B canal + 1B RSSI + texto (C6_RECEBIDO_CAB_V4)
#define C6_MSG_ESTADO      12   // 6B MAC destino + 1B ok
#define C6_MSG_FAREJO      13   // c6_farejo_lote_t + n x c6_farejo_reg_t
#define C6_MSG_RECEBIDO_CRU 14  // 6B MAC origem + 1B rssi + 1B canal + 1B marca (bit0 difusao) + bytes crus
#define C6_MSG_INFO        15   // c6_info_t
#define C6_MSG_CSI         16   // c6_csi_cab_t + bytes crus de CSI
#define C6_MSG_FTM         17   // c6_ftm_rep_t
#define C6_MSG_154         18   // c6_154_cab_t + bytes crus do quadro 802.15.4
#define C6_MSG_PM          19   // texto: a tabela de travas de PM do C6 (esp_pm_dump_locks), sob C6_AJ_PM
#define C6_MSG_VISITA      20   // c6_visita_t: o que aconteceu numa visita a outro canal (C6_AJ_VISITA)

// QUANTOS msg_id CADA LADO ESCUTA. O peer_data do C6 tem tabela FIXA de 8
// callbacks (EH_CP_FEAT_PEER_DATA_MAX_HANDLERS); o 9o registro falha calado e
// aquela mensagem passa a ser ignorada. Hoje o C6 escuta 8 (1..8): tabela cheia. Comando novo
// do P4 para o C6 entra como CHAVE do C6_MSG_HOST_AJUSTE, nao como msg_id novo.
// O sentido C6 -> P4 nao tem esse teto (o host cresce a tabela).

// VERSAO DO CONTRATO. Vai no PRONTO (byte 7) e no INFO. Firmware antigo do C6
// manda o PRONTO com 7 bytes so: quem le trata "sem byte 7" como versao 1.
//   1 - ESP-NOW (texto, dois dialetos) e canal
//   2 - + farejador promiscuo, ESP-NOW cru, INFO
//   3 - + CSI, FTM, 802.15.4 (cada um sob pedido do P4)
//   4 - + canal e RSSI no RECEBIDO; visita a outro canal (C6_AJ_VISITA)
#define C6_PROTO_VERSAO    4
#define C6_RECEBIDO_CAB_V4 9    // bytes antes do texto no RECEBIDO v4 (7 nos anteriores)
#define C6_CAP_ESPNOW      0x01
#define C6_CAP_FAREJO      0x02
#define C6_CAP_CRU         0x04
#define C6_CAP_INFO        0x08
// Estes 3 so acendem se o modulo foi COMPILADO no C6 (depende do sdkconfig do
// c6/). Firmware gravado sem um deles deixa o bit zerado, e o P4 esconde a
// funcao - e como as evolucoes ficam do lado do P4 sem reabrir o aparelho.
#define C6_CAP_CSI         0x10
#define C6_CAP_FTM         0x20
#define C6_CAP_154         0x40
// PRONTO v2: 6B MAC + 1B canal + 1B C6_PROTO_VERSAO + 1B C6_CAP_*

// --- C6_MSG_HOST_AJUSTE: chaves --------------------------------------------
#define C6_AJ_INFO         1    // sem valor: responde C6_MSG_INFO
#define C6_AJ_CRU          2    // 1B: 1 = repassar todo ESP-NOW recebido tambem como C6_MSG_RECEBIDO_CRU
#define C6_AJ_IP           3    // 4B: o IPv4 do P4 (ordem da rede) - com o host dormindo o C6 responde o ARP dele
#define C6_AJ_PM           4    // sem valor: responde C6_MSG_PM (quem impede o light sleep do C6)
// A JANELA DO ESP-NOW. Com o ESP-NOW iniciado o padrao do IDF e a janela
// MAXIMA: o radio nunca dorme entre beacons (modem sleep sem efeito - medido no
// C6: a trava "wifi" presa 99% do tempo). 2B intervalo + 2B janela, em ms
// (little-endian): a cada 'intervalo' o radio fica 'janela' ms ouvindo o
// ESP-NOW. janela 0xFFFF = sempre ouvindo (o padrao); intervalo 0 = o do IDF.
#define C6_AJ_ESPNOW_JANELA 5
// VISITA A OUTRO CANAL SEM SOLTAR O ROTEADOR (prova de conceito, ver
// docs/ESPNOW_CANAIS.md). 1B canal + 2B espera_ms (little-endian) + 6B MAC +
// bytes. Com bytes: esp_now_switch_channel_tx (vai, manda, espera, volta). Sem
// bytes: esp_now_remain_on_channel (vai, escuta, volta). Cada etapa volta como
// C6_MSG_VISITA.
#define C6_AJ_VISITA       6

// --- C6_MSG_HOST_RADIO: sub-comandos ---------------------------------------
// Os extras do radio, cada um ligado/desligado por aqui. Todos valem a MESMA
// regra do farejo: o receptor fica ligado enquanto o modo esta no ar, e cada um
// DESLIGA SOZINHO se o P4 nao reenviar a config em C6_RADIO_VALIDADE_MS (um app
// que fechou nao pode deixar o radio gastando). FTM e a excecao: e um disparo
// unico, sem renovacao.
#define C6_RX_CSI          1    // c6_csi_cfg_t
#define C6_RX_FTM          2    // c6_ftm_cfg_t (disparo unico)
#define C6_RX_154          3    // c6_154_cfg_t
#define C6_RADIO_VALIDADE_MS 10000

// --- FAREJADOR (modo promiscuo) ----------------------------------------------
// O esp_hosted NAO repassa o modo promiscuo (os IDs existem no rpc_v2.proto,
// mas nao ha implementacao nos dois lados). Aqui ele roda NO C6 e o P4 recebe
// so o RESUMO: o C6 agrega por MAC durante `lote_ms` e manda um lote. Um canal
// movimentado passa de mil quadros por segundo; quadro a quadro pelo SDIO seria
// mil interrupcoes, mallocs e eventos por segundo no P4. Em lote sao 4.
//
// VALIDADE: o farejo DESLIGA SOZINHO se o P4 nao reenviar a configuracao em
// C6_FAREJO_VALIDADE_MS. O promiscuo deixa o receptor ligado o tempo todo (sem
// modem sleep); um app que fechou ou travou nao pode deixar o radio gastando.
// Reenviar a MESMA configuracao so renova, nao reinicia o salto de canal.
//
// CANAIS: `canais` e mascara (bit N = canal N). Zero = fica no canal atual.
// Com mais de um bit o C6 salta de canal a cada `permanencia_ms` - mas SO solto
// do roteador (tab5_wifi_modo_so_radio): associado, trocar de canal derruba o
// WiFi, entao o C6 fica no canal do roteador e ignora a mascara. Ao desligar,
// volta ao canal em que estava.
#define C6_FAREJO_VALIDADE_MS 10000
#define C6_FAREJO_LOTE_MAX    48     // registros por mensagem (48 x 12 + 6 = 582 B)

#define C6_FJ_MGMT    0x01   // filtro: quadros de gerencia (beacon, probe...)
#define C6_FJ_DADOS   0x02   // filtro: quadros de dados

typedef struct __attribute__((packed)) {
  uint8_t  liga;             // 0 = desliga ja
  uint8_t  filtro;           // C6_FJ_*; 0 = os dois
  uint16_t canais;           // mascara; 0 = canal atual
  uint16_t permanencia_ms;   // por canal no salto; 0 = 200
  uint16_t lote_ms;          // periodo do lote; 0 = 250 (minimo 50)
  int8_t   rssi_min;         // descarta mais fraco que isto; 0 = aceita tudo
  uint8_t  reserva;
  uint8_t  alvo[6];          // so este MAC; zeros = todos
} c6_farejo_cfg_t;           // 16 B

// O que cada MAC fez no periodo (bits de c6_farejo_reg_t.tipos)
#define C6_FT_BEACON   0x01  // anunciou rede (beacon / probe response): e um AP
#define C6_FT_PROCURA  0x02  // probe request: aparelho procurando rede (celular!)
#define C6_FT_DADOS    0x04  // quadro de dados
#define C6_FT_PARA_AP  0x08  // dados com ToDS: e uma ESTACAO falando com o AP
#define C6_FT_DO_AP    0x10  // dados com FromDS: e o AP falando
#define C6_FT_GERENCIA 0x20  // outra gerencia (auth, assoc, deauth, acao)

typedef struct __attribute__((packed)) {
  uint8_t  canal;            // canal do radio quando o lote fechou
  uint8_t  n;                // registros que seguem
  uint16_t perdidos;         // MACs que nao couberam na tabela do periodo
  uint16_t quadros;          // quadros vistos no periodo (satura em 65535)
} c6_farejo_lote_t;          // 6 B

typedef struct __attribute__((packed)) {
  uint8_t  mac[6];           // transmissor (addr2)
  int8_t   rssi_ult;         // ultimo
  int8_t   rssi_max;
  int8_t   rssi_med;         // media do periodo
  uint8_t  n;                // quadros do periodo (satura em 255)
  uint8_t  tipos;            // C6_FT_*
  uint8_t  canal;            // canal onde foi ouvido
} c6_farejo_reg_t;           // 12 B

typedef struct __attribute__((packed)) {
  uint8_t  proto;            // C6_PROTO_VERSAO
  uint8_t  caps;             // C6_CAP_*
  uint8_t  canal;
  uint8_t  farejando;        // 1 = promiscuo ligado agora
  uint32_t heap_livre;
  uint32_t heap_min;
  uint32_t no_ar_s;          // desde o boot do C6
  uint32_t quadros;          // farejados desde o boot
  // Diagnostico dos extras do radio (so firmware que os traz; o P4 aceita o
  // INFO curto de um C6 mais velho e deixa isto zerado).
  int16_t  csi_err;          // primeiro esp_err_t nao-OK ao ligar o CSI (0 = tudo OK)
  int16_t  z154_err;         // idem para o 802.15.4
  uint32_t csi_cb;           // vezes que o driver chamou o callback do CSI
  uint32_t csi_env;          // records de CSI entregues a fila para o P4
  uint32_t z154_rx;          // quadros 802.15.4 recebidos pelo radio (antes do filtro de ritmo)
  int16_t  csi_err2;         // resultado da ULTIMA vez que o CSI foi ligado (0 = ligou)
  uint8_t  csi_etapa;        // onde parou: 1 config, 2 callback, 3 ligar
  uint8_t  csi_modo;         // 1 = CSI ligado agora, 0 = desligado
  // (ESP_FAIL no csi_err = o WiFi do C6 foi iniciado com csi_enable 0. Quem
  // manda esse campo e o P4, no esp_wifi_init - ver main/hal/tab5_wifi.cpp.)
  uint32_t saida_perdas;     // mensagens descartadas por saida cheia (o P4 nao consumiu a tempo)
  uint8_t  z154_estado;      // 0 nunca ligado, 1 ouvindo, 2 dormindo (driver habilitado, RF solto)
  uint8_t  chip_rev;         // 0x80 | maior<<4 | menor (0 = firmware que nao informa)
  uint8_t  flags;            // C6_INFO_F_* (firmware c6-4 em diante; antes era reserva = 0)
  uint8_t  sono_estado;      // C6_SONO_* (firmware c6-5 em diante; antes era reserva = 0)
  // O C6 DORMINDO COM O WI-FI ASSOCIADO (firmware c6-5). Contado no proprio
  // C6 - o P4 nao ve a serial dele: quantas vezes entrou em light sleep, o
  // tempo somado la dentro, e quantas vezes o enlace foi desmontado/remontado.
  uint32_t sono_n;
  uint32_t sono_ms;
  uint16_t sono_entradas;    // vezes que o P4 pediu (POWER_SAVE_ON) e o SDIO caiu
  uint16_t sono_despertares; // vezes que o enlace voltou (pelo P4 ou por trafego)
  // O que o P4 mandou para a rede e o C6 passou ao Wi-Fi (esp_wifi_internal_tx).
  uint32_t tx_wifi_n;
  uint32_t tx_wifi_erros;
  int16_t  tx_wifi_ultimo_err;
  uint8_t  sta_conectada;    // o esp_hosted acha que a estacao esta associada
  uint8_t  reserva_sono;
  // O FILTRO com o host dormindo: o que o C6 resolveu sozinho, sem acordar o P4.
  uint32_t filtro_arp;       // ARP pelo IP do P4, respondido pelo C6
  uint32_t filtro_descartes; // broadcast/multicast e ARP alheio, descartados
  uint32_t filtro_acordou;   // quadros para o P4 que o acordaram
  // MOTIVO DE CADA DESPERTAR (flag C6_INFO_F_MOTIVOS). Campos novos so no FIM.
  uint16_t acordou_ip;        // IPv4 para o IP do P4 / IPv6 unicast
  uint16_t acordou_espnow;    // ESP-NOW direto para nos
  uint16_t acordou_guarda;    // guardados que passaram do prazo
  uint16_t acordou_msg;       // outra mensagem nossa
  uint16_t acordou_p4;        // o P4 baixou o CMD
  uint16_t acordou_outro;     // o resto: eventos do proprio esp_hosted
  uint32_t filtro_ip_alheio;  // IPv4 para outro IP (multicast convertido, broadcast dirigido)
  uint32_t filtro_v6_grupo;   // IPv6 multicast
  uint16_t guardados;         // mensagens guardadas e entregues depois
  uint16_t guardados_perdas;  // guarda cheia
} c6_info_t;                 // 108 B (firmware c6-6; o P4 aceita os mais curtos)
// C6_SONO_*: em que pe esta o "host dorme" do lado do C6.
#define C6_SONO_SEM        0      // firmware sem a funcao (ou mais velho)
#define C6_SONO_ACORDADO   1      // enlace de pe, light sleep proibido (trava)
#define C6_SONO_DORMINDO   2      // SDIO desmontado, light sleep livre, CMD arma o despertar
#define C6_INFO_V1_TAM 20
#define C6_INFO_F_COREDUMP 0x01   // ha retrato de travamento guardado na particao coredump do C6
#define C6_INFO_F_EM_PROVA 0x02   // imagem nova (OTA) ainda nao confirmada pelo VIVO    // tamanho do INFO de quem nao traz o diagnostico
#define C6_INFO_F_MOTIVOS  0x04   // o INFO traz os motivos de despertar e os filtros novos (c6-6)

// --- CSI (Channel State Information) ------------------------------------------
// O estado do canal por quadro recebido: amplitude/fase das subportadoras. E o
// que da "precisao absurda" para presenca e movimento - o padrao muda quando
// algo entre o emissor e o C6 se mexe, mesmo sem o aparelho na mao. O C6 entrega
// o CSI CRU; a conta (variancia, correlacao) fica no P4.
//
// FLOOD: um AP movimentado gera muito CSI. `min_intervalo_ms` descarta no C6 os
// quadros que vem rapido demais - um a cada intervalo basta para movimento. O
// filtro por MAC (so o alvo) corta o resto.
typedef struct __attribute__((packed)) {
  uint8_t  liga;
  uint8_t  so_alvo;          // 1 = so o MAC alvo
  uint8_t  alvo[6];
  uint16_t min_intervalo_ms; // minimo entre records enviados; 0 = 100
  int8_t   rssi_min;         // descarta mais fraco; 0 = tudo
  uint8_t  reserva;
} c6_csi_cfg_t;              // 12 B

// QUE QUADROS GERAM CSI. O CSI e medido nos campos de treino OFDM do preambulo
// (L-LTF, HT-LTF, HE-LTF). Beacon de 2,4 GHz costuma sair a 1 Mbps (11b, DSSS),
// que nao tem nenhum deles: nao gera CSI. Sem modo promiscuo, o C6 so ve os
// quadros endereçados a ele - com o WiFi parado, quase nada. Para um fluxo
// constante, quem le precisa provocar trafego (o 'radio csi' pinga o roteador,
// como o esp-csi da Espressif); para CSI de outros aparelhos, farejo ligado.
//
// O driver do C6 entrega ate 1023 B (rx_channel_estimate_len tem 10 bits):
// L-LTF 128 B, HT20 ate 256, HT40 e HE20 mais. O teto abaixo cobre o maximo, e
// o bit CORTADO avisa se um dia nao cobrir.
#define C6_CSI_MAX 1024
typedef struct __attribute__((packed)) {
  uint8_t  mac[6];           // de quem veio
  int8_t   rssi;
  uint8_t  canal;
  uint8_t  sec_canal;
  uint8_t  flags;            // C6_CSI_F_* e o formato do quadro (C6_CSI_FORMATO)
  uint16_t len;              // bytes de CSI que seguem (<= C6_CSI_MAX)
  uint32_t t_us;             // carimbo de recepcao do C6
} c6_csi_cab_t;             // 16 B
#define C6_CSI_F_HT40      0x01   // ha canal secundario (40 MHz)
#define C6_CSI_F_W0_RUIM   0x02   // os 4 primeiros bytes sao invalidos (limite do hardware: first_word_invalid)
#define C6_CSI_F_CORTADO   0x04   // o driver entregou mais que C6_CSI_MAX
// Formato do quadro, bits 4..7 (cur_bb_format do driver): 0 11b, 1 11g,
// 2 HT, 3 VHT, 4 HE SU, 5 HE MU, 6 HE ER SU, 7 HE TB.
#define C6_CSI_FORMATO(f)  ((uint8_t)((f) >> 4))

// --- FTM (Fine Timing Measurement, 802.11mc) ---------------------------------
// Distancia por tempo de voo, contra um AP que fale FTM (responder). Disparo
// unico: o P4 pede, o C6 roda uma sessao e responde com o relatorio.
typedef struct __attribute__((packed)) {
  uint8_t  peer[6];          // AP responder
  uint8_t  canal;
  uint8_t  frm_count;        // quadros na rajada: 0(auto),8,16,24,32,64
  uint16_t burst_period;     // unidades de 100 ms; 0 = auto
} c6_ftm_cfg_t;             // 10 B

typedef struct __attribute__((packed)) {
  uint8_t  peer[6];
  uint8_t  status;           // 0 = sucesso
  uint8_t  num;              // quadros usados
  uint32_t rtt_est_ns;       // tempo de voo ida-e-volta estimado
  uint32_t dist_est_cm;      // distancia estimada pelo controlador
  uint32_t rtt_raw_ns;       // com status 0xFF: o esp_err_t do initiate_session
} c6_ftm_rep_t;             // 20 B
// status: 0..6 = wifi_ftm_status_t do driver (0 sucesso, 1 sem suporte no
// outro lado, 2 recusado, 3 sem resposta, 4 falha, 5 sem medida valida, 6
// encerrado). 0xFF = o C6 nem conseguiu iniciar - o motivo vai em rtt_raw_ns.
#define C6_FTM_NAO_INICIOU 0xFF

// --- 802.15.4 (o outro radio do C6: Thread / Zigbee / cru) -------------------
// O C6 tem um radio IEEE 802.15.4 alem do WiFi/BT. Em recepcao crua ele ouve o
// trafego de malhas Thread e Zigbee no canal pedido (11..26). Coexiste com o
// WiFi pelo mesmo arbitro do BLE (o C6 liga esp_coex_wifi_i154_enable). O C6 so repassa os quadros crus; decodificar
// e do P4.
typedef struct __attribute__((packed)) {
  uint8_t  liga;
  uint8_t  canal;            // 11..26
  uint8_t  promiscuo;        // 1 = sem filtro de endereco (ouve a malha toda); 0 = so
                             // quadros para o PAN/endereco do C6, que nao tem nenhum: quase nada
  uint8_t  reserva;
  uint16_t min_intervalo_ms; // afunila o repasse; 0 = sem limite
  uint16_t reserva2;
} c6_154_cfg_t;             // 8 B

#define C6_154_MAX 127       // tamanho maximo de um quadro 802.15.4
typedef struct __attribute__((packed)) {
  uint8_t  canal;
  int8_t   rssi;
  uint8_t  lqi;              // qualidade do enlace (0..255)
  uint8_t  len;              // bytes do quadro que seguem (<= C6_154_MAX)
  uint32_t t_us;
} c6_154_cab_t;             // 8 B

// --- VISITA A OUTRO CANAL (C6_AJ_VISITA -> C6_MSG_VISITA) -------------------
#define C6_VIS_PEDIDO   1   // a chamada voltou: erro = o esp_err_t dela
#define C6_VIS_TX_FIM   2   // WIFI_EVENT_ACTION_TX_STATUS: status = wifi_action_tx_status_type_t
#define C6_VIS_ROC_FIM  3   // WIFI_EVENT_ROC_DONE: status = wifi_roc_done_status_t
#define C6_VIS_ENVIO    4   // callback de envio do ESP-NOW: status = esp_now_send_status_t (0 = ok)
#define C6_VIS_ENCERRADA 5  // a visita inteira acabou (todos os quadros): status 1 = algum saiu.
                            // O P4 so pede a proxima depois deste aviso (o C6 tem fila de 4).
typedef struct __attribute__((packed)) {
  uint8_t  etapa;        // C6_VIS_*
  uint8_t  canal;        // o canal visitado
  uint8_t  canal_agora;  // o canal do radio quando o aviso saiu (0 = nao consultado)
  uint8_t  associado;    // 1 = a estacao seguia conectada ao roteador (2 = nao consultado)
  uint8_t  status;
  int32_t  erro;         // esp_err_t (so em C6_VIS_PEDIDO)
  uint32_t t_us;         // esp_timer do C6: a diferenca entre etapas da a duracao
} c6_visita_t;          // 13 B

// Limite do ESP-NOW v1.0, que e o que os ESP32 e ESP32-S3 falam (Cardputer,
// Basic, StickC, M5Paper). O v2.0 vai a 1470, mas SO se os dois lados
// suportarem - e nao suportam.
#define C6_TEXTO_MAX      250

// Quanto o C6 espera pelo "estou te ouvindo" do P4 depois de subir com firmware
// novo. Sem esse aviso no prazo, ele mesmo aponta o boot de volta para a imagem
// anterior e reinicia.
//
// A conta: o C6 reinicia 5 s depois do `end`, o P4 se reinicia em seguida e
// leva uns 15-25 s ate a stack do esp_hosted subir. 120 s da folga para um boot
// lento sem deixar o usuario olhando para um aparelho mudo por muito tempo.
#define C6_PRAZO_HOST_S   120

// --- RASTREIO do bring-up do C6 (so medicao) ---------------------------------
// Espelho de eh_cp_transport_sdio.c (mudanca 10 do esp_hosted). O C6 grava 8 bytes
// nos registradores W8-W9 do SDIO (0x9C..0xA3 no host); o P4 le por CMD52.
// NAO muda C6_PROTO_VERSAO: e so diagnostico.
#define C6_RAST_N        8      // bytes lidos
#define C6_RAST_ASSIN    0xA5   // byte 6: C6 com rastreio
// Ordem dos bytes
#define C6_RAST_PASSO      0
#define C6_RAST_CICLO      1    // montagens do escravo desde o boot do C6 (mod 256)
#define C6_RAST_INIT_RET   2    // 0xFF nao enviado; 0 ok; 1 falhou
#define C6_RAST_DONO       3    // 0 livre, 1 send_task atual, 2 outra (orfa), 0xFF nao medido
#define C6_RAST_ORFAS      4    // vezes que o send_task foi apagado com a trava na mao
#define C6_RAST_EVENTOS    5
#define C6_RAST_ASSIN_POS  6
#define C6_RAST_INITS_OK   7    // INITs enviados ok desde o boot do C6 (mod 256)
// Passos
#define C6_RAST_P_NENHUM          0
#define C6_RAST_P_ESCRAVO_MONTADO 1
#define C6_RAST_P_PS_OFF          2
#define C6_RAST_P_OPEN_DATA_PATH  3
#define C6_RAST_P_OPEN_ADIADO     4
#define C6_RAST_P_RESET_TASK      5
#define C6_RAST_P_FEATURES_OK     6
#define C6_RAST_P_INIT_MONTADO    7
#define C6_RAST_P_ESPERA_TRAVA    8
#define C6_RAST_P_TRANSMITINDO    9
#define C6_RAST_P_INIT_ENVIADO    10
// Bits de eventos
#define C6_RAST_E_PS_OFF       0x01
#define C6_RAST_E_OPEN         0x02
#define C6_RAST_E_CLOSE        0x04
#define C6_RAST_E_PS_ON        0x08
#define C6_RAST_E_ESP_RESET    0x10
#define C6_RAST_E_GIVE_FALHOU  0x20   // o give do host_reset_sem falhou
#define C6_RAST_E_SEM_SEM      0x40   // OPEN sem host_reset_sem
