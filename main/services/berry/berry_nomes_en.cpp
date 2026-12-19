// Nomes em ingles dos modulos Berry.
//
// Cada modulo tem uma tabela de pares { "portugues", "ingles" }. O modulo
// ganha os dois nomes: tela.retangulo e screen.rect sao a MESMA funcao.
//
// Regras:
//  - So entra o que MUDA de nome. Nome que ja e ingles ou sigla (pwm, i2c,
//    serial, camera, mesh, json, ip, mac, msg, total, volume...) fica de fora.
//  - Funcoes em snake_case minusculo; constantes em MAIUSCULAS.
//  - Dentro de um modulo, o nome em ingles nao pode repetir nem ser igual a
//    um nome em portugues de outra funcao do mesmo modulo.
//  - Ao criar uma funcao nova num modulo, ponha o par aqui tambem.
//  - Cada tabela termina com { nullptr, nullptr }.
#include "berry_interno.hpp"

// tela -> screen
const nome_en_t EN_TELA[] = {
  { "largura", "width" },
  { "imagem", "image" },
  { "imagem_tamanho", "image_size" },
  { "altura", "height" },
  { "cor", "color" },
  { "dentro", "inside" },
  { "limpar", "clear" },
  { "retangulo", "rect" },
  { "circulo", "circle" },
  { "linha", "line" },
  { "texto", "text" },
  { "botao", "button" },
  { "medir", "measure" },
  { "cortar", "truncate" },
  { "arredondado", "round_rect" },
  { "triangulo", "triangle" },
  { "camada", "layer" },
  { "alvo", "target" },
  { "colar", "paste" },
  { "liberar", "free" },
  { "ESQUERDA", "LEFT" },
  { "CENTRO", "CENTER" },
  { "DIREITA", "RIGHT" },
  { "PRETO", "BLACK" },
  { "BRANCO", "WHITE" },
  { "VERMELHO", "RED" },
  { "VERDE", "GREEN" },
  { "AZUL", "BLUE" },
  { "AMARELO", "YELLOW" },
  { "CIANO", "CYAN" },
  { "LARANJA", "ORANGE" },
  { "CINZA", "GRAY" },
  { "ROXO", "PURPLE" },
  { "ROSA", "PINK" },
  { "CINZA_CLARO", "LIGHT_GRAY" },
  { nullptr, nullptr },
};

// sistema -> system
const nome_en_t EN_SISTEMA[] = {
  { "redesenhar", "redraw" },
  { "agora", "now" },
  { "hora", "time" },
  { "data", "date" },
  { "bateria", "battery" },
  { "bip", "beep" },
  { "avisar", "notify" },
  { "giro", "gyro" },
  { "energia", "power" },
  { "rede", "network" },
  { "acordado", "awake" },
  { "periodo", "period" },
  { "acumular", "accumulate" },
  { "hora_de", "format_time" },
  { "fundo", "background" },
  { "fundo_estado", "background_state" },
  { "fundo_lista", "background_list" },
  { "memoria", "memory" },
  { "memoria_nivel", "memory_level" },
  { "repouso", "asleep" },
  { "recursos", "resources" },
  { nullptr, nullptr },
};

// teclado -> keyboard
const nome_en_t EN_TECLADO[] = {
  { "abrir", "open" },
  { "fechar", "close" },
  { "aberto", "is_open" },
  { "fisico", "physical" },
  { "APAGAR", "BACKSPACE" },
  { "ESQUERDA", "LEFT" },
  { "DIREITA", "RIGHT" },
  { "CIMA", "UP" },
  { "BAIXO", "DOWN" },
  { nullptr, nullptr },
};

// cartao -> card
const nome_en_t EN_CARTAO[] = {
  { "ler", "read" },
  { "gravar", "write" },
  { "anexar", "append" },
  { "existe", "exists" },
  { "lista", "list" },
  { nullptr, nullptr },
};

// arquivos -> files
const nome_en_t EN_ARQUIVOS[] = {
  { "pasta", "folder" },
  { "lista", "list" },
  { "ler", "read" },
  { "copiar", "copy" },
  { "estado", "state" },
  { "cancelar", "cancel" },
  { "apagar", "delete" },
  { "renomear", "rename" },
  { "criar_pasta", "create_folder" },
  { nullptr, nullptr },
};

// espnow -> espnow (mesmo nome)
const nome_en_t EN_ESPNOW[] = {
  { "pronto", "ready" },
  { "enviar", "send" },
  { "enviar_para", "send_to" },
  { "enviar_todos", "send_all" },
  { "n", "count" },
  { "canal", "channel" },
  { "estado", "state" },
  { "vistos", "seen" },
  { "ultimo", "last" },
  { "canal_fixo", "fixed_channel" },
  { "fixar_canal", "fix_channel" },
  { "janela", "window" },
  { "nao_lidas", "unread" },
  { "marcar_lidas", "mark_read" },
  { "ronda", "sweep" },
  { "visita_possivel", "can_visit" },
  { "pares", "peers" },
  { nullptr, nullptr },
};

// mesh -> mesh (mesmo nome)
const nome_en_t EN_MESH[] = {
  { "estado", "state" },
  { "n_nos", "node_count" },
  { "no", "node" },
  { "n_msgs", "message_count" },
  { "meu", "my_node" },
  { "enviar", "send" },
  { nullptr, nullptr },
};

// camera -> camera (mesmo nome)
const nome_en_t EN_CAMERA[] = {
  { "ligar", "start" },
  { "desligar", "stop" },
  { "ligada", "running" },
  { "erro", "error" },
  { "faixa", "strip" },
  { "foto", "photo" },
  { "foto_estado", "photo_state" },
  { "ultima", "last" },
  { nullptr, nullptr },
};

// gnss -> gnss (mesmo nome)
const nome_en_t EN_GNSS[] = {
  { "ligar", "start" },
  { "desligar", "stop" },
  { "ligado", "running" },
  { "satelites", "satellites" },
  { "versao", "version" },
  { "tempo", "time" },
  { nullptr, nullptr },
};

// musica -> music
const nome_en_t EN_MUSICA[] = {
  { "pasta", "folder" },
  { "lista", "list" },
  { "tocar", "play" },
  { "pausar", "pause" },
  { "proxima", "next" },
  { "anterior", "previous" },
  { "parar", "stop" },
  { "ir_para", "seek" },
  { "estado", "state" },
  { "espectro", "spectrum" },
  { "cor", "color" },
  { "aleatorio", "shuffle" },
  { "repetir", "repeat" },
  { "playlist_criar", "playlist_create" },
  { "playlist_apagar", "playlist_delete" },
  { "playlist_por", "playlist_add" },
  { "playlist_tirar", "playlist_remove" },
  { "playlist_tocar", "playlist_play" },
  { "capa", "cover" },
  { "duracao", "duration" },
  { "pendrive", "usb_drive" },
  { "FAIXAS", "BANDS" },
  { nullptr, nullptr },
};

// webradio -> webradio (mesmo nome)
const nome_en_t EN_WEBRADIO[] = {
  { "tocar", "play" },
  { "tocar_estacao", "play_station" },
  { "parar", "stop" },
  { "pausar", "pause" },
  { "pular", "skip" },
  { "estado", "state" },
  { "buscar", "search" },
  { "resultados", "results" },
  { "favoritas", "favorites" },
  { "favoritar", "favorite" },
  { "e_favorita", "is_favorite" },
  { "ultima", "last" },
  { "atual", "current" },
  { "versao", "version" },
  { nullptr, nullptr },
};

// lan -> lan (mesmo nome)
const nome_en_t EN_LAN[] = {
  { "analisar", "analyze" },
  { "cancelar", "cancel" },
  { "estado", "state" },
  { "resumo", "summary" },
  { "aparelhos", "devices" },
  { "vizinhas", "neighbors" },
  { "versao", "version" },
  { "portas", "ports" },
  { "qualidade", "quality" },
  { "qualidade_resultado", "quality_result" },
  { "historico", "history" },
  { nullptr, nullptr },
};

// idioma -> language
const nome_en_t EN_IDIOMA[] = {
  { "atual", "current" },
  { "nome", "name" },
  { "escolher", "choose" },
  { nullptr, nullptr },
};

// transferencia -> clipboard
const nome_en_t EN_TRANSFERENCIA[] = {
  { "copiar", "copy" },
  { "colar", "paste" },
  { nullptr, nullptr },
};

// rede -> network
const nome_en_t EN_REDE[] = {
  { "pedir", "request" },
  { "estado", "state" },
  { "resposta", "response" },
  { "cancelar", "cancel" },
  { "codificar", "url_encode" },
  { nullptr, nullptr },
};

// ajustes -> settings
const nome_en_t EN_AJUSTES[] = {
  { "brilho", "brightness" },
  { "tela_segundos", "screen_timeout" },
  { "casa", "home" },
  { "fuso", "timezone" },
  { nullptr, nullptr },
};

// tema -> theme
const nome_en_t EN_TEMA[] = {
  { "FUNDO", "BACKGROUND" },
  { "SUPERFICIE", "SURFACE" },
  { "SUPERFICIE_ALTA", "SURFACE_HIGH" },
  { "LINHA", "LINE" },
  { "TEXTO", "TEXT" },
  { "TEXTO_2", "TEXT_2" },
  { "TEXTO_3", "TEXT_3" },
  { "DESTAQUE", "ACCENT" },
  { "DESTAQUE_SUAVE", "ACCENT_SOFT" },
  { "SOBRE_DESTAQUE", "ON_ACCENT" },
  { "SUCESSO", "SUCCESS" },
  { "ALERTA", "WARNING" },
  { "PERIGO", "DANGER" },
  { "APP_AZUL", "APP_BLUE" },
  { "APP_CIANO", "APP_CYAN" },
  { "APP_VERDE", "APP_GREEN" },
  { "APP_LIMA", "APP_LIME" },
  { "APP_AMARELO", "APP_YELLOW" },
  { "APP_LARANJA", "APP_ORANGE" },
  { "APP_VERMELHO", "APP_RED" },
  { "APP_ROSA", "APP_PINK" },
  { "APP_ROXO", "APP_PURPLE" },
  { "APP_GRAFITE", "APP_GRAPHITE" },
  { "RAIO_P", "RADIUS_S" },
  { "RAIO_M", "RADIUS_M" },
  { "RAIO_G", "RADIUS_L" },
  { "MARGEM", "MARGIN" },
  { "LETRA_LEGENDA", "FONT_CAPTION" },
  { "LETRA_CORPO", "FONT_BODY" },
  { "LETRA_SUBTITULO", "FONT_SUBTITLE" },
  { "LETRA_TITULO", "FONT_TITLE" },
  { "LETRA_GRANDE", "FONT_LARGE" },
  { "TOQUE_MIN", "MIN_TOUCH" },
  { nullptr, nullptr },
};

// pinos -> pins
const nome_en_t EN_PINOS[] = {
  { "lista", "list" },
  { "saida", "output" },
  { "entrada", "input" },
  { "escrever", "write" },
  { "ler", "read" },
  { "analogico", "analog" },
  { "soltar", "release" },
  { "i2c_procurar", "i2c_scan" },
  { "i2c_escrever", "i2c_write" },
  { "i2c_ler", "i2c_read" },
  { "i2c_fechar", "i2c_close" },
  { "serial_enviar", "serial_send" },
  { "serial_receber", "serial_receive" },
  { "serial_fechar", "serial_close" },
  { "CIMA", "UP" },
  { "BAIXO", "DOWN" },
  { nullptr, nullptr },
};
