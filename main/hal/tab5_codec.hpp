// CODEC ES8388 do Tab5 - o volume no proprio DAC e a deteccao de fone.
//
// POR QUE O CODEC E NOSSO: o M5Unified so tem volume digital (multiplica as
// amostras), que perde resolucao em volume baixo. Aqui o volume vai para os
// registradores do DAC do ES8388 (passo de 0,5 dB), entao as amostras seguem
// com os 16 bits. E com fone ligado o alto-falante (amplificador SPK_EN, no
// expansor PI4IOE5V6408 em 0x43) fica desligado.
//
// REGRA DE I2C: so a tarefa de interface fala I2C. Por isso
// tab5_codec_volume() so guarda o numero (qualquer tarefa pode chamar) e
// tab5_codec_vigiar() - chamada so pela interface - e quem escreve no codec.
//
// A CONFERIR NO APARELHO (comando "som"): a polaridade do HP_DET (ver
// FONE_NIVEL_ALTO no .cpp) e se o fone realmente fica mudo no alto-falante
// com o amplificador desligado.
#pragma once

#include <stdint.h>
#include <stddef.h>

// Callback de M5.Speaker.setCallback(): liga/desliga o codec e o amplificador.
bool tab5_codec_cb(void* args, bool enabled);

// Volume 0..255 (0 = mudo). Nao fala I2C: so guarda; a interface aplica.
void tab5_codec_volume(uint8_t v);
uint8_t tab5_codec_volume_atual(void);

// Chamar so da tarefa de interface, a cada ciclo: aplica o volume novo e
// vigia o fone (alto-falante ligado: a cada 500 ms; parado: a cada 5 s).
void tab5_codec_vigiar(uint32_t agora_ms);

// Ha fone no conector (ultima leitura)?
bool tab5_codec_fone(void);

// Texto curto com o estado, para o comando "som".
void tab5_codec_estado(char* txt, size_t n);

// AQUECIMENTO DO CODEC FRIO (medido no aparelho). Depois de o alto-falante ser
// ligado (begin(): ES8388 e amplificador), o DAC so fica audivel no fim da
// rampa "click-free" do codec. Um tom de 80-90 ms inteiro cabia dentro dela:
// o primeiro bip depois de o alto-falante desligar saia mudo, mesmo no volume
// maximo, e o segundo tocava. Quem toca som com o codec frio comeca com este
// tanto de silencio (ver sistema_beep e o fluxo em kernel/core_som.cpp).
// Se ainda perder o comeco do som, aumente aqui.
#define TAB5_CODEC_AQUECER_MS 180u
