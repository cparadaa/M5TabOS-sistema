// Toque GT911 (ILI9881C do Tab5) sem "dedo fantasma" quando o I2C falha.
//
// DEFEITO DO DRIVER DO M5GFX (Touch_GT911.inl, getTouchRaw): se a leitura do
// I2C falha, o buffer interno (_readdata) continua com a ULTIMA leitura boa e
// o getTouchRaw devolve esses pontos como se fossem novos. Se o ultimo estado
// bom tinha um dedo, uma unica falha de I2C vira dedo parado na tela (toque
// segurado). Os membros sao private, entao nao ha como consertar por heranca
// simples: esta classe refaz so o getTouchRaw, com buffer proprio, e devolve
// 0 pontos quando a leitura falha. O resto (init/sleep/wakeup) e do original.
//
// COMO ENTRA: tab5_toque_gt911_instalar(), chamada uma vez depois do M5.begin().
#pragma once

#include <M5Unified.h>
#include <stdint.h>
#include "driver/gpio.h"

// Troca o toque do painel pelo Toque_GT911. So age no ILI9881C (GT911); nos
// outros paineis nao faz nada. Devolve true se trocou. Chamar uma vez, depois
// do M5.begin().
bool tab5_toque_gt911_instalar(void);

// Quantas leituras de I2C falharam desde o boot (para diagnostico).
uint32_t tab5_toque_gt911_falhas(void);

// Pino INT do GT911 (e o que escolhe o endereco I2C no reset). Unico lugar
// do sistema que diz qual GPIO e.
constexpr gpio_num_t TAB5_GT911_PINO_INT = GPIO_NUM_23;

// ---------------------------------------------------------------------------
// VIGIA, LUPA, RAIO-X E REINICIO DO GT911
// ---------------------------------------------------------------------------
// Tudo daqui para baixo so na tarefa de interface (a dona do I2C interno e do
// toque): nunca duas leituras do chip ao mesmo tempo. So agem no ILI9881C
// (GT911); nas telas TDDI nao fazem nada. A politica (o que fazer com o
// "forcar leitura") fica no kernel; aqui e so o chip.

// REINICIO DO GT911 pelo pino de reset (TP_RST, expansor 0x43 saida 5), a
// mesma sequencia do boot: INT em alto durante o reset (fica no endereco
// 0x14, o que o driver ja usa). Para o GT911 "mudo": visto em 13-14/11/2026,
// ele passou a pulsar o INT ~10x/s SEM nunca ter relatorio pronto, e so voltou
// com o aparelho reiniciado - em repouso a tela nao acordava mais. Leva ~130 ms.
// false = nao e GT911, ou o expansor nao respondeu. NAO entra no contador do
// vigia (ver tab5_gt911_reiniciar_e_contar).
bool tab5_gt911_reiniciar(void);

// Reinicio pedido de fora do vigia (console): igual ao de cima, e se deu certo
// soma no contador de reinicios do vigia.
void tab5_gt911_reiniciar_e_contar(void);

// Contadores do vigia (para o diagnostico do sistema).
typedef struct { uint32_t falhas, presos, surdos, forcados, reinicios; uint8_t status; } tab5_gt911_vigia_t;
void tab5_gt911_vigia_contadores(tab5_gt911_vigia_t* out);

// Vigia com a tela acesa: chamar em toda volta da interface. 'pulsos' = total
// de pulsos do INT desde o boot (contados pela ISR do kernel). Devolve true
// quando a proxima leitura do toque deve ser FORCADA pelo I2C.
bool tab5_gt911_vigiar(uint32_t t, bool tocando, uint32_t pulsos);
// Lupa (3 s de olhar o byte de estado a cada volta depois de uma anomalia).
void tab5_gt911_lupa(uint32_t t);
// Vigia em repouso (o mudo com a tela apagada). Devolve true = forcar leitura.
bool tab5_gt911_vigiar_repouso(uint32_t t, bool tocando, uint32_t pulsos, bool em_repouso);
// Raio-x no log (identificacao, firmware, configuracao, estado).
void tab5_gt911_raio_x(uint32_t pulsos);
// Leitura do toque esperando o pino INT (true) ou indo ao I2C toda volta (false).
// Nao faz nada se nao ha toque ou nao e GT911: so o driver do GT911 olha o pino.
void tab5_gt911_esperar_pino(bool esperar);
