// USB-A - a porta host do Tab5 (o pendrive que alguem espeta).
//
// HARDWARE (esquema oficial, ver docs/USB_A_E_FONE.md): o conector USB-A vai
// ao controlador OTG 2.0 de ALTA VELOCIDADE do P4 (pinos dedicados, PHY
// proprio) - outro controlador e outros pinos que os do USB-C. Nada daqui
// briga com o console, com o modo pendrive (o Tab5 virando disco do
// computador, services/tab5_pendrive) nem com o I2S do alto-falante. Os 5V
// do conector saem por uma chave com limite de corrente (MT9700) ligada pelo
// USB5V_EN do expansor - no perfil de energia, campo usb_a_5v, imposto pela
// preferencia ajustes_usb_a() (kernel/core.cpp).
//
// O QUE ESTE SERVICO FAZ: espetou um pendrive, ele aparece montado em
// /usb (FAT32 ou exFAT - components/fatfs liga o exFAT; NTFS e os do Mac
// nao, e a tabela de particoes tem que ser MBR, nao GPT), avisa
// o sistema (tab5_volumes_mudou -> AVISO_VOLUMES) e poe o aviso "Pendrive"
// na barra, que abre o app Musica. Tirou: quem estava lendo e avisado pelo
// tab5_volume_disponivel() e tem ate 3 s para soltar; depois o disco some.
//
// QUEM USA nao chama nada daqui direto: usa services/tab5_volumes
// (montar/desmontar por caminho). As funcoes abaixo sao do sistema, do
// console ('usb') e do proprio tab5_volumes.
//
// TAREFAS (pilhas na PSRAM): "usb_lib" (a USB Host Library), "usb_msc" (o
// driver da classe - as leituras do pendrive terminam nela, por isso a
// prioridade acima de quem le) e "usb" (montar, desmontar, ler o aparelho).
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define TAB5_USB_RAIZ  "/usb"

// No boot, depois de sistema_iniciar(). Com o ajuste desligado nao sobe nada.
void tab5_usb_iniciar(void);

// O ajuste mudou (Ajustes, console). Liga/desliga os 5V do conector (pelo
// perfil de energia) e, ligando a primeira vez, sobe a pilha USB. Desligar
// corta a energia: o pendrive sai como se tivesse sido arrancado.
void tab5_usb_ligar(bool ligar);

// Segura / solta o pendrive (ver tab5_volumes.hpp). false = nao ha pendrive
// montado (ou ele esta saindo).
bool tab5_usb_montar(void);
void tab5_usb_desmontar(void);

// Ha um pendrive montado em /usb, e ele nao esta saindo.
bool tab5_usb_presente(void);

// EJETAR - antes de tirar um pendrive em que o sistema GRAVOU (o Arquivos
// copiando para ele). Arrancar no meio de uma gravacao deixa o FAT pela
// metade; ejetar espera quem segura o pendrive soltar (ate 'espera_ms'),
// desmonta - o FatFs grava o que tinha em cache - e avisa "pode tirar".
// O aparelho continua plugado e com energia, mas sem /usb: so volta a montar
// quando for tirado e espetado de novo (ou quando os 5V caem no repouso e
// voltam). Bloqueia: nunca da tarefa de interface.
typedef enum {
  USB_EJETADO = 0,
  USB_EJETAR_SEM_PENDRIVE,   // nao havia pendrive montado
  USB_EJETAR_EM_USO,         // alguem segurou alem do prazo: continua montado
} tab5_usb_ejetar_t;
tab5_usb_ejetar_t tab5_usb_ejetar(uint32_t espera_ms);

// O nome do pendrive (rotulo do volume; sem rotulo, o produto que ele diz
// ser); "" sem pendrive.
void tab5_usb_nome(char* out, size_t tam);

// O drive do FatFs do pendrive montado (para hal/tab5_fat), ou -1.
int tab5_usb_drive(void);

// Espaco do pendrive, em bytes. Pode demorar (o FAT conta os livres na
// primeira vez): fora da interface.
bool tab5_usb_espaco(uint64_t* total, uint64_t* livre);

// O USB-A NO REPOUSO (chamado pelo kernel, da interface: ao apagar a tela, a
// cada volta do repouso e ao acender). O conector NAO tem pino que avise "algo
// foi espetado": quem ve um aparelho chegar e o proprio controlador USB, e so
// com os 5V ligados. Entao, com a tela apagada e ninguem lendo do pendrive
// (nenhum tab5_usb_montar de pe - a musica tocando dele segura) e nada que nao
// seja disco plugado (um fone carregando pelo conector fica), os 5V caem:
// o pendrive desmonta, o aparelho some e o sono leve, que ele segurava, volta.
// Ao acender a tela os 5V voltam e o pendrive monta de novo sozinho (~1 s).
// Espetar algo com a tela apagada so e visto quando ela acender.
// O corte e feito pela tarefa "usb" (um evento por vez, nunca no meio de
// reconhecer/instalar um aparelho): fica adiado enquanto a porta esta
// reconhecendo e e refeito quando ela solta (ou o aparelho/disco sai).
void tab5_usb_repouso(bool repouso);
// Os 5V estao cortados por tab5_usb_repouso (o perfil nao os religa).
bool tab5_usb_cortado(void);

// A SERIAL NA USB-A (classe CDC-ACM): o rádio Meshtastic C6L, cujo USB-C é o
// USB Serial/JTAG da Espressif (VID 0x303A), espetado direto na USB-A - um
// cabo só, com energia e dados. Quem usa é o enlace do Mesh
// (mesh/tab5_mesh_enlace_usb.cpp). Só um aparelho na porta por vez (sem hub): um
// pendrive espetado no lugar continua funcionando como sempre, e a serial fica
// "ausente" até o C6L voltar. Aparelho serial é aberto sozinho ao ser espetado.
// Não mexe nas linhas DTR/RTS (no USB Serial/JTAG elas resetam o chip ou o põem
// em modo de gravação) e não ajusta velocidade (o CDC dele a ignora).

// Há uma serial aberta (o C6L está espetado e respondeu à abertura).
bool tab5_usb_serial_presente(void);

// Lê até 'max' bytes do que o aparelho mandou (guardados em um buffer de 4 KB:
// quem demora a ler perde o excesso). Espera até 'espera_ms' pelo primeiro
// byte; 0 não bloqueia. Devolve quantos bytes leu (0 = nada).
size_t tab5_usb_serial_ler(uint8_t* buf, size_t max, uint32_t espera_ms);

// Escreve n bytes de uma vez. false se nada foi escrito (sem aparelho, saindo
// ou sem resposta no prazo): nunca "true" sem ter escrito. Bloqueia até ~300 ms.
bool tab5_usb_serial_escrever(const uint8_t* d, size_t n);

// Quem usa a serial (o Mesh) avisa aqui. Enquanto true, os 5V da USB-A NÃO são
// cortados com a tela apagada (tab5_usb_repouso): o C6L tem que ficar vivo para
// as mensagens chegarem. O CUSTO: com um aparelho na porta o host USB segura o
// sono leve do P4 (o controlador precisa mandar o SOF a cada milissegundo, ou
// o aparelho se desliga - ver sistema_recurso RECURSO_USB_HOST em tab5_usb.cpp),
// então o repouso fica no consumo do "sono leve proibido", como já é com o Mesh
// pelo Grove; e os 5V do conector seguem ligados alimentando o rádio.
void tab5_usb_serial_usar(bool usar);

// Para o console e a tela de diagnostico.
typedef struct {
  bool     ligado;          // pilha USB de pe e 5V pedidos
  bool     aparelho;        // ha algo plugado (qualquer aparelho)
  uint8_t  velocidade;      // 0 baixa (1,5 Mb/s), 1 cheia (12), 2 alta (480)
  uint16_t vid, pid;
  uint8_t  classe;          // bDeviceClass (0 = cada interface diz a sua)
  char     produto[40];     // o que o aparelho diz ser (UTF-8)
  bool     disco;           // o aparelho e um disco (classe MSC) e foi instalado
  bool     montado;         // ... e o FAT dele montou em /usb
  bool     ejetado;         // ... e foi ejetado (tab5_usb_ejetar): pode tirar
  uint32_t setores, setor_bytes;
  int      refs;            // quem segura o pendrive agora
  uint32_t conexoes;        // aparelhos vistos desde o boot
  char     erro[64];        // o ultimo problema ("" = nenhum)
} tab5_usb_estado_t;
void tab5_usb_estado(tab5_usb_estado_t* out);

// MEDIDAS (ADR-002 fase 2) - so diagnostico: por que um pendrive "as vezes nao
// e reconhecido". Cada etapa, do 5V ao /usb montado, tem o seu contador; console
// 'usb medidas [zerar]'. Os campos de F2/F3 ficam 0 ate esses commits entrarem.
typedef struct {
  uint32_t janela_ms;              // desde o boot ou o ultimo zerar
  uint32_t ligou_5v;               // vezes que os 5V voltaram (boot, ligar, acordar)
  uint32_t descritor;              // enumeracoes que chegaram ao descritor (filtro do IDF)
  uint32_t enum_com_sono;          // ... com o sono leve liberado naquele instante
  uint32_t aparelhos;              // NEW_DEV recebidos
  uint32_t aparelho_ocupado;       // NEW_DEV ignorado: ainda havia um aparelho aberto
  uint32_t abrir_falhou;           // usb_host_device_open falhou
  uint32_t discos;                 // MSC_DEVICE_CONNECTED recebidos
  uint32_t disco_ocupado;          // ... ignorado: ainda havia um disco instalado
  uint32_t instalar_falhou;        // msc_host_install_device falhou
  int32_t  instalar_erro;          // o ultimo esp_err_t dessa falha
  uint32_t montou;                 // /usb montado
  uint32_t montar_falhou;          // msc_host_vfs_register falhou
  int32_t  montar_erro;            // o ultimo esp_err_t dessa falha
  uint32_t sem_vaga_drive;         // F3: todos os drives do FatFs ocupados
  uint32_t saidas;                 // DEV_GONE recebidos
  uint32_t fila_cheia;             // eventos perdidos (a fila da tarefa "usb" estava cheia)
  int32_t  ate_aparelho_ms;        // 5V -> NEW_DEV, o ultimo (-1 = nenhum desde os 5V)
  int32_t  ate_aparelho_maior_ms;
  int32_t  ate_montar_ms;          // 5V -> /usb montado, o ultimo (-1 = nenhum)
  int32_t  ate_montar_maior_ms;
  uint32_t espetados_quentes;      // chegaram mais de 10 s depois dos 5V (espetados com a porta ligada)
  uint32_t porta_segurou;          // F2: vezes que a porta segurou o sono leve
  uint32_t porta_sem_aparelho;     // F2: ... e o prazo venceu sem aparelho chegar
  uint32_t corte_adiado;           // F5: corte dos 5V no repouso adiado porque a porta estava reconhecendo
} tab5_usb_medidas_t;
void tab5_usb_medidas(tab5_usb_medidas_t* out);
void tab5_usb_medidas_zerar(void);
