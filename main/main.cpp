// M5tabOS - esqueleto de sistema com aplicativos para o M5Stack Tab5.
//
// app_main = SETUP. Inicializa, aplica o perfil de energia de boot, cria a
// tarefa de interface e retorna. Quando ele retorna, o FreeRTOS destroi a
// tarefa "main" e devolve a stack dela ao heap - a interface continua rodando.

#include "esp_app_desc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "cJSON.h"
#include <M5Unified.h>

#include "app.h"
#include "tab5_power.hpp"
#include "tab5_i2c_interno.hpp"   // tab5_i2c_iniciar (a trava do I2C interno)
#include "tab5_energia_medidas.hpp"   // medidas de sono leve e corrente (ADR-004 fase 1)
#include "tab5_codec.hpp"
#include "tab5_toque_gt911.hpp"
#include "ajustes.h"
#include "tab5_emoji.hpp"
#include "tab5_ui.hpp"
#include "tab5_monitor.hpp"   // tab5_mem_marco - o extrato da RAM interna
#include "tab5_pendrive.hpp"
#include "tab5_usb.hpp"
#include "tab5_arquivos.hpp"
#include "tab5_c6_sono.hpp"
#include "tab5_heap_psram.hpp"
#include "ligacoes_hal.hpp"   // sistema_ligar_hal

static const char *TAG = "main";

// O cJSON monta uma arvore de nos pequenos (~100 bytes cada): uma busca de 30
// estacoes do radio online deixa 70 a 80 KB deles, que na RAM interna
// fragmentariam o heap que o Wi-Fi e o TLS precisam. Com os ganchos, TODO o
// cJSON do sistema aloca na PSRAM. Chamada no inicio do app_main, antes de
// qualquer uso (um no criado antes seria liberado por outra funcao - o
// heap_caps_free serve aos dois, mas assim nao ha o que pensar).
static void cjson_na_psram(void)
{
    cJSON_Hooks hooks = {
        .malloc_fn = [](size_t n) -> void* { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); },
        .free_fn = heap_caps_free,
    };
    cJSON_InitHooks(&hooks);
}

// extern "C" e OBRIGATORIO: o startup do IDF e C e procura o simbolo "app_main"
// cru. Sem isso o C++ decora para _Z8app_mainv e o link falha.
extern "C" void app_main(void)
{
    // A trava do I2C interno nasce antes de qualquer tarefa e do tab5_power_config.
    tab5_i2c_iniciar();
    // O perfil de boot e a UNIAO do que os apps precisam que EXISTA (IMU, mic,
    // alto-falante, RTC) - decisoes que so podem ser tomadas antes do begin.
    // Tudo que e chaveavel depois fica desligado aqui e e ligado por app.
    // Os ajustes precisam vir ANTES do begin: o brilho inicial da tela ja sai
    // do que o usuario escolheu, sem piscar no valor padrao e corrigir depois.
    // Extrato da RAM interna (tab5_monitor.hpp): cada marco anota quanto a
    // etapa anterior consumiu. O primeiro e a linha de base do heap.
    cjson_na_psram();
    // Liga as portas do HAL ao kernel antes de qualquer tarefa, camera, Grove ou sono do C6.
    sistema_ligar_hal();
    tab5_mem_marco("boot: app_main");
    ajustes_iniciar();
    tab5_mem_marco("ajustes (NVS)");

    tab5_perfil_t boot = sistema_perfil_de_boot();

    // As preferencias do usuario valem JA NO BOOT, nao a partir do primeiro app
    // aberto. Antes so o brilho era imposto aqui, e o 5V do Grove nascia
    // desligado mesmo com a preferencia gravada como ligada.
    sistema_impor_preferencias(boot);

    auto cfg = M5.config();
    tab5_power_config(cfg, boot);     // fase 1: antes do begin
    tab5_heap_psram_conferir();       // heap da PSRAM inteiro? se nao, reinicia limpo (tab5_heap_psram.hpp)
    M5.begin(cfg);                    // trilhos, painel MIPI-DSI, touch
    tab5_power_aplicar(boot);         // fase 2: depois do begin (o esp_pm_configure inicial)
    tab5_energia_medidas_iniciar();   // callbacks do sono leve, para medir (ADR-004 fase 1)
    tab5_mem_marco("M5.begin (painel, toque)");
    tab5_painel();                    // qual das tres telas (tab5_power.hpp) - antes de mexer no relogio
    tab5_toque_gt911_instalar();      // toque GT911 que nao inventa dedo se o I2C falhar

    // VOLUME salvo, aplicado JA - antes que qualquer app toque o primeiro som
    // (M5.Speaker.tone()/playWav() sobe o ES8388 sozinho, na hora, ver o
    // aviso grande em ajustes.h). Sem isto, o primeiro som de uma sessao
    // sairia no volume de fabrica do objeto Speaker, so corrigindo depois se
    // o usuario passasse por Ajustes.
    tab5_codec_volume(ajustes_volume());

    // EMOJI, UMA VEZ SO, PARA O SISTEMA INTEIRO. Precisa vir depois do begin
    // (o callback e um metodo do painel, que so existe daqui para frente) e
    // antes de qualquer app poder desenhar texto - dai o lugar, logo no boot.
    // Nenhum app precisa saber que isto existe: e o mesmo desenho do resto do
    // kernel, "quem desenha texto nao deveria se preocupar com isso".
    tab5_emoji_iniciar();
    tab5_mem_marco("emoji");

    // FONTE PADRAO DO SISTEMA INTEIRO. setFont() e ESTADO GLOBAL do display
    // (nao faz parte de TextStyle - ver o aviso identico em tab5_ui.hpp), entao
    // definir uma vez aqui, antes de qualquer app desenhar, vale para kernel e
    // apps sem que nenhum precise chamar setFont() sozinho.
    //
    // TAB5_FONTE_CORPO vive em tab5_ui.hpp (troca em andamento,: a
    // Font0 embutida virou Font4, que nao deu conforto de leitura e virou
    // DejaVu24 - so muda ali, nao aqui). Quem desenha um TITULO usa a
    // Orbitron_Light por cima e restaura o corpo depois (ver tab5_fonte_titulo
    // / tab5_fonte_corpo em tab5_ui.hpp); todo o resto do sistema fica nela.
    tab5_fontes_iniciar();   // as fontes suaves (tab5_ui.hpp) - antes do primeiro texto
    M5.Display.setFont(TAB5_FONTE_CORPO);
    tab5_mem_marco("fontes");

    ESP_LOGI(TAG, "display %dx%d", M5.Display.width(), M5.Display.height());
    tab5_power_log("boot");

    // Logo DEPOIS do M5.begin(), que e quando o painel MIPI-DSI e inicializado:
    // se e o painel que prende a CPU no maximo, a trava dele aparece aqui e nao
    // antes. E a medicao que substitui a nossa deducao sobre o clock travado.
    tab5_power_travas("apos M5.begin");

    // O SPLASH ("M5Tab OS" na tela) NAO desenha aqui - moveu para dentro de
    // vTaskInterface (kernel/core.cpp), depois de tab5_power_relogio_dpi(). Ver o
    // aviso la: desenhar antes daquele ponto significa desenhar antes do
    // painel assumir o relogio final, e a troca de relogio remonta o DSI e
    // apaga o que estiver na tela - foi exatamente a piscada observada em
    // .
    sistema_iniciar();

    // MODO PENDRIVE: o aviso e a vigia do cabo (liga o pendrive sozinho ao
    // conectar num computador, so com o ajuste ligado). Depois do sistema: ela
    // consulta o app aberto e a tela de bloqueio.
    tab5_pendrive_servico_iniciar();
    tab5_mem_marco("pendrive (servico)");

    // USB-A: o pendrive que alguem espetar aparece em /usb (e na Musica).
    // Os 5V do conector ja vieram do perfil de boot (ajustes_usb_a).
    tab5_usb_iniciar();
    tab5_mem_marco("USB-A (host)");
    // O C6 dormindo associado no repouso, se o ajuste estiver ligado.
    tab5_c6_sono_iniciar(ajustes_c6_sono());
    tab5_mem_marco("C6 sono (tarefa)");

    tab5_mem_marco("sistema_iniciar (fim)");
    ESP_LOGI(TAG, "M5tabOS %s iniciado - boot concluido", esp_app_get_description()->version);
}
