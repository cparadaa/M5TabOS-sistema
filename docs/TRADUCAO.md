# Tradução do M5tabOS — o que falta (levantamento de 09/12/2026)

Como funciona: `tr("texto em português")` em todo texto desenhado; nas páginas web, `{{texto}}` (sem aspas, barra invertida, tags ou entidades dentro); `N_()` para
texto guardado em tabela e traduzido na hora de desenhar; `ferramentas/idiomas.py`
junta os textos em `idiomas/M5tabOS.pot` e atualiza `idiomas/*.po` (o `en.po` vai
embutido; outro `.po` no cartão em `apps/Sistema/idiomas/` vira idioma novo sem
compilar). Ver `main/services/idioma.h`.

Situação em 09/12 (fim do dia): **2923 de 2923 textos traduzidos** no `en.po` (apps, console, serviços e páginas web).
A Ajuda do Editor de Berry já tem inglês (`docs/BERRY_API.en.md`, escolhida por
`berry_ajuda()` pelo idioma da interface).

| Área | Situação | Esforço |
|---|---|---|
| `en.po`: 195 vazias de apps (Mesh 130, Tarefas 54, outros 11) | **feito em 09/12** | — |
| `en.po`: 134 vazias do console (aparecem no app Terminal) | **feito em 09/12** (nomes de comando ficam em português) | — |
| Apps Radar, Azimutal, Trilha, Cobra | **feito em 09/12** (144 textos; linhas com espaços no fim mantêm o comprimento) | — |
| Textos soltos em serviços (erros do rádio e do catálogo, bateria vazia, erro de script Berry, cópia de arquivos) | **feito em 09/12** (`N_()` no serviço, `tr()` na tela). Fica: "servidor recusou (HTTP %d)" e o erro cru no console/web/Berry | — |
| Páginas web (portal, rede, mesh, editor, terminal, rádio, câmera, janelas.js) | **feito em 09/12**: `{{texto}}` na página, o servidor troca por `tr()` ao mandar (`tab5_web_pagina`); ETag inclui o idioma. Fica: respostas de erro JSON do C e o aviso "o servidor do Tab5 foi desligado" da página Mesh (comparado no JS) | — |
| Erros dos módulos Berry (~60, quem vê é o programador) | **não vai ser feito** (decisão do usuário, 10/12): Berry não é parte do sistema, cada um escreve o seu | — |
| Exemplos Berry (12 de 13 com texto fixo, ~180 frases) | **não vai ser feito** (mesmo motivo: não vão para quem baixa) | — |
| README, BERRY.md, ESCREVENDO_APPS.md em inglês | **feito em 10/12** (`README.en.md`, `docs/BERRY.en.md`, `docs/ESCREVENDO_APPS.en.md`; link no topo de cada um). API.md, ARQUITETURA.md e os outros docs técnicos seguem só em português | — |

Ordem sugerida: 1) as 195 vazias de apps; 2) `tr()` em Radar/Azimutal/Trilha/Cobra;
3) textos soltos dos serviços; 4) as 134 do console; 5) páginas web (começar pelo
portal e `tab5_web_janelas.js`, que todas usam); 6) exemplos Berry; 7) erros da API
Berry; 8) documentos.

Cuidados: `tab5_botao` já encolhe o texto para caber; `drawString` direto (Radar,
Azimutal) não. A fonte do corpo tem Latin-1 e alguns símbolos (`ferramentas/gerar_fontes.py`).
Os nomes da API Berry ficam em português (são a API); a doc em inglês os explica.
