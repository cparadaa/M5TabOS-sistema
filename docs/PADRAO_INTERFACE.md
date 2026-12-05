# Padrão de interface do M5tabOS (esqueleto)

**Aprovado pelo usuário em 23/11/2026** (lembrete dele: o padrão de cor vale
sempre — tudo de `tab5_tema.hpp`, nunca cor solta). Serve de régua para toda tela nova
ou refeita (apps em C e em Berry), para nada mais ficar "perdido".
Números conferidos no código em 23/11.

## 1. Faixas da tela

| Faixa | Quem desenha | Altura | Onde está |
|---|---|---|---|
| Barra de status | sistema | 64 px | `kernel/shell_barra.cpp`, `ALTURA_BARRA` |
| **Cabeçalho do app** | app (peça comum, a criar) | 72 px | proposta: `kit_cabecalho` |
| Corpo do app | app | o resto | `sistema_area()` menos o cabeçalho |
| Barra de navegação | sistema | 72 px | `kernel/shell_barra.cpp`, `ALTURA_NAV` |

Área que o app recebe (`sistema_area()`): deitado 1280 × 584 em (0,64);
em pé 720 × 1144 em (0,64). O app nunca desenha fora dela.

## 2. Cabeçalho (igual em todos os apps)

- **Voltar é sempre a SETA "<"**, no canto esquerdo, azul (`TEMA_DESTAQUE`),
  desenhada a traço. **Nunca a palavra "VOLTAR"**, "< Voltar" nem "< Scripts".
- Alvo de toque da seta: **72 × 72 no mínimo** (`TEMA_TOQUE_MIN`). Hoje há alvos
  de 48 a 64 px de altura, abaixo do mínimo.
- Título logo depois da seta, `TEMA_TEXTO`, altura `TEMA_LETRA_TITULO` (40).
- Até 3 ações à direita (ícones, alvo 72 × 72), ex.: lixeira, buscar.
- Sem caixa: o cabeçalho fica sobre `TEMA_FUNDO`; uma linha `TEMA_LINHA`
  embaixo só se o corpo rolar.
- A primeira tela do app não tem seta (quem sai do app é a casinha da barra de
  navegação). Todo nível abaixo do primeiro tem seta.
- A tecla ESC do teclado faz o mesmo que a seta.

## 3. Moldes do corpo (escolher um, não inventar outro)

- **A. Lista com cartões**: grupos (`kit_grupo`) e cartões (`kit_cartao_*`) com
  linhas do kit (`kit_info`, `kit_chave`, `kit_passo`, `kit_ir`, `kit_acao`,
  `kit_escolha`). Ex.: Ajustes, Energia.
- **B. Trilho + página**: trilho lateral de 90 px com ícone em pílula e nome
  embaixo, páginas espaçadas pela altura, toque na vaga inteira. Ex.: Mesh.
  Em pé o trilho continua à esquerda.
- **C. Lista + detalhe**: coluna da lista (~280 px) e o detalhe ao lado. Em pé
  o detalhe ocupa a tela inteira e ganha cabeçalho com seta. Ex.: Conversas, Nós.

## 4. Regras fixas

- Cores só de `tab5_tema.hpp` (nada de RGB solto no app).
- Margem `TEMA_MARGEM` (24); espaços `TEMA_ESPACO_*`; raios `TEMA_RAIO_*`.
- Todo alvo de toque com no mínimo 72 px (`TEMA_TOQUE_MIN`).
- Desenho e toque usam a mesma conta de geometria (alvos do kit refeitos a cada desenho).
- Fonte: Roboto suave do sistema (`tab5_fonte_suave`); mono só para terminal/editor.
- Ação perigosa (apagar, esquecer, restaurar): segundo toque em até 4 s
  ("toque de novo para confirmar"), cor `TEMA_PERIGO`.
- Linha que leva a outra página termina com `kit_chevron` (">").
- Texto que vem de fora (nomes, mensagens) passa por `tab5_emoji_preparar`.
- Peça repetida vai para o kit (`kernel/kit`), não é copiada entre apps.

## 5. O que falta para cumprir (lista de trabalho)

- Criar `kit_cabecalho(d, area, titulo, com_seta)` e `kit_chevron_voltar` no kit.
  Hoje a seta "<" está copiada em `app_arquivos.cpp` e `app_config.cpp`.
- Trocar o "VOLTAR" em texto pela seta:
  - `app_mesh_conversa.cpp`, `app_mesh_desenho.cpp`, `app_mesh_cfg.cpp`
  - `app_energia.cpp`, `app_trilha.cpp` (2 lugares), `app_terminal.cpp`, `terminal_ssh.cpp`
  - `app_editor.cpp` ("< Scripts"), `app_radar.cpp`
  - Ficam como texto: botões de ação no meio da página ("Voltar à lista") e o
    "VOLTAR" do assistente de boas-vindas (é "passo anterior", não navegação).
- Subir os alvos de voltar para 72 × 72 (Ajustes, Arquivos, Energia, Editor, Trilha, Mesh, Terminal).
- Triângulo de voltar da barra de navegação (`NAV_VOLTAR`) existe mas não é usado:
  decidir se sai ou se vira o voltar do sistema.
- Módulo Berry: expor o mesmo cabeçalho para os apps em Berry.
