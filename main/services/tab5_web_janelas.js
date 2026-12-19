"use strict";
/* JANELAS: gerenciador de janelas das paginas do Tab5 (servido em /janelas.js).
   Sem dependencias. Usa as variaveis de /tema.css.

   const j = new Janelas(elemento, {
     prefixo: "tab5.portal.",            // chave do localStorage (arranjo e posicoes)
     arranjo: "abas",                    // "abas" | "lado" | "grade" | "soltas" (o padrao)
     semFaixaEmAbas: true,               // no arranjo "abas" esconde a faixa (quem usa tem outra forma de trocar, como a doca do portal)
     aoMudarVisibilidade: (id, visivel) => {},   // janela apareceu ou foi escondida
     aoFechar: (id) => {},               // depois que o usuario (ou o codigo) fechou
     aoFocar: (id) => {},                // a janela passou a ser a focada (clique, abrir ou codigo)
     aoNova: (grupo) => {},              // o usuario tocou no "+" no fim da faixa (so aparece com grupo ativo)
   });
   j.abrir(id, titulo, cor, elementoConteudo, iconeSvg, grupo)   // ja aberta: so foca
   j.fechar(id)  j.focar(id)  j.minimizar(id)  j.maximizar(id)   // maximizar alterna
   j.definirArranjo("grade")   j.arranjo   j.forcarArranjo("abas" | null)   // forcado nao e gravado
   j.existe(id)  j.ids()  j.focada  j.total

   GRUPOS (opcional): 'grupo' em abrir() junta janelas (o portal usa o nome do app). Com um grupo
   ativo, so as janelas dele aparecem (os arranjos valem so para elas) e a faixa mostra so as abas
   dele, mais o "+". Focar uma janela ativa o grupo dela. Sem grupo, tudo funciona como antes.
   j.grupoAtivo   j.esconder(true)   // esconde TODAS as janelas (sem recarregar) e volta com false

   Regras: o elemento de conteudo NUNCA muda de pai ao trocar de arranjo (um iframe
   recarregaria); so os estilos mudam. A faixa de abas no alto e a "barra de tarefas":
   mostra todas as janelas (tambem as minimizadas) e serve para focar ou fechar. */
class Janelas {
  constructor(raiz, opcoes = {}) {
    this._opc = opcoes;
    this._chave = (opcoes.prefixo || "tab5.janelas.") + "estado";
    this._j = {};            // id -> { id, titulo, cor, icone, el, aba, min, z }
    this._ordem = [];        // ids, na ordem em que foram abertos
    this._z = 0;             // contador de foco (a ultima focada tem o maior)
    this._vistos = {};       // id -> ultimo valor enviado a aoMudarVisibilidade
    this._forcado = null;
    this.focada = null;
    this.maximizada = null;
    this.grupoAtivo = null;  // so as janelas deste grupo aparecem (null = todas)
    this._escondido = false;
    const salvo = this._ler();
    this._arranjo = Janelas.ARRANJOS.includes(salvo.arranjo) ? salvo.arranjo : (opcoes.arranjo || "soltas");
    this._soltas = salvo.soltas || {};   // id -> { x, y, l, a } em px
    this._pesos = salvo.pesos || {};     // id -> largura relativa no arranjo "lado"

    Janelas._estilo();
    raiz.classList.add("jn-raiz");
    this._faixa = document.createElement("div");
    this._faixa.className = "jn-faixa";
    this._area = document.createElement("div");
    this._area.className = "jn-area";
    // O "+" no fim da faixa: nova janela do grupo ativo.
    this._mais = document.createElement("button");
    this._mais.className = "jn-bt jn-mais";
    this._mais.title = "{{Nova janela}}";
    this._mais.setAttribute("aria-label", "{{Nova janela}}");
    this._mais.innerHTML = '<svg viewBox="0 0 12 12"><path d="M6 2v8M2 6h8"/></svg>';
    this._mais.onclick = () => { if (this._opc.aoNova && this.grupoAtivo) this._opc.aoNova(this.grupoAtivo); };
    this._faixa.appendChild(this._mais);
    raiz.append(this._faixa, this._area);
    this._divisorias = [];
    this._arrastando = false;

    new ResizeObserver(() => this._arrumar()).observe(this._area);
    // Atalho simples: Ctrl+Alt+setas troca a janela focada.
    document.addEventListener("keydown", (e) => {
      if (!e.ctrlKey || !e.altKey) return;
      const d = e.key === "ArrowRight" || e.key === "ArrowDown" ? 1 : e.key === "ArrowLeft" || e.key === "ArrowUp" ? -1 : 0;
      const lista = this._ordem.filter((id) => this._noGrupo(this._j[id]));   // so as do grupo ativo
      if (!d || !lista.length || this._escondido) return;
      e.preventDefault();
      const i = lista.indexOf(this.focada);
      this.focar(lista[(i + d + lista.length) % lista.length]);
    });
  }

  get arranjo() { return this._forcado || this._arranjo; }
  get total() { return this._ordem.length; }
  existe(id) { return !!this._j[id]; }
  ids() { return this._ordem.slice(); }

  // ---- abrir, fechar, focar... --------------------------------------------------
  abrir(id, titulo, cor, conteudo, icone, grupo) {
    if (this._j[id]) { this.focar(id); return; }
    const el = document.createElement("div");
    el.className = "jn-janela";
    el.innerHTML = '<div class="jn-titulo"><span class="jn-ic"></span><span class="jn-nome"></span>' +
      '<button class="jn-bt" data-a="min" title="{{Minimizar}}" aria-label="{{Minimizar}}"><svg viewBox="0 0 12 12"><path d="M2 9h8"/></svg></button>' +
      '<button class="jn-bt" data-a="max" title="{{Maximizar}}" aria-label="{{Maximizar}}"><svg viewBox="0 0 12 12"><rect x="2" y="2" width="8" height="8" rx="1"/></svg></button>' +
      '<button class="jn-bt jn-fechar" data-a="fechar" title="{{Fechar}}" aria-label="{{Fechar}}"><svg viewBox="0 0 12 12"><path d="M2.5 2.5l7 7M9.5 2.5l-7 7"/></svg></button></div>' +
      '<div class="jn-corpo"></div><div class="jn-canto" title="{{Arraste para mudar o tamanho mantendo a proporção (com Shift, livre)}}"></div>';
    const w = { id, titulo, cor, grupo: grupo || null, icone: icone || "", el, min: false, z: 0, aba: null };
    el.querySelector(".jn-nome").textContent = titulo;
    this._pintarIcone(el.querySelector(".jn-ic"), w);
    el.querySelector(".jn-corpo").appendChild(conteudo);
    el.addEventListener("pointerdown", () => { if (this.focada !== id) this.focar(id); }, true);
    el.querySelector(".jn-titulo").addEventListener("dblclick", () => this.maximizar(id));
    for (const b of el.querySelectorAll(".jn-bt")) {
      b.onclick = () => ({ min: () => this.minimizar(id), max: () => this.maximizar(id), fechar: () => this.fechar(id) })[b.dataset.a]();
    }
    this._arrastar(el.querySelector(".jn-titulo"), w, "mover");
    this._arrastar(el.querySelector(".jn-canto"), w, "tamanho");
    // A aba na faixa (focar) com o x (fechar).
    const aba = document.createElement("div");
    aba.className = "jn-aba";
    aba.tabIndex = 0;
    aba.innerHTML = '<span class="jn-ic"></span><span class="jn-nome"></span><button class="jn-bt" title="{{Fechar}}" aria-label="{{Fechar}}"><svg viewBox="0 0 12 12"><path d="M2.5 2.5l7 7M9.5 2.5l-7 7"/></svg></button>';
    this._pintarIcone(aba.querySelector(".jn-ic"), w);
    aba.querySelector(".jn-nome").textContent = titulo;
    aba.onclick = () => this.focar(id);
    aba.onkeydown = (e) => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); this.focar(id); } };
    aba.querySelector("button").onclick = (e) => { e.stopPropagation(); this.fechar(id); };
    w.aba = aba;
    this._faixa.insertBefore(aba, this._mais);
    this._area.appendChild(el);
    this._j[id] = w;
    this._ordem.push(id);
    this.focar(id);
  }

  // Troca o titulo de uma janela (na barra dela e na aba da faixa).
  renomear(id, titulo) {
    const w = this._j[id];
    if (!w) return;
    w.titulo = titulo;
    w.el.querySelector(".jn-nome").textContent = titulo;
    if (w.aba) w.aba.querySelector(".jn-nome").textContent = titulo;
  }

  fechar(id) {
    const w = this._j[id];
    if (!w) return;
    w.el.remove();       // o iframe sai junto: o app para de gastar o Tab5
    w.aba.remove();
    delete this._j[id];
    this._ordem = this._ordem.filter((x) => x !== id);
    if (this.maximizada === id) this.maximizada = null;
    if (this.focada === id) this.focada = this._proxima();
    this._acompanharGrupo();
    this._arrumar();
    if (this._opc.aoFechar) this._opc.aoFechar(id);
  }

  focar(id) {
    const w = this._j[id];
    if (!w) return;
    w.min = false;
    w.z = ++this._z;
    this.focada = id;
    if (w.grupo) this.grupoAtivo = w.grupo;       // focar uma janela traz o grupo dela
    if (this.maximizada) this.maximizada = id;   // maximizada acompanha a janela focada
    this._arrumar();
    if (this._opc.aoFocar) this._opc.aoFocar(id);
  }

  minimizar(id) {
    const w = this._j[id];
    if (!w) return;
    w.min = true;
    if (this.maximizada === id) this.maximizada = null;
    if (this.focada === id) this.focada = this._proxima();
    this._acompanharGrupo();
    this._arrumar();
  }

  maximizar(id) {
    if (!this._j[id]) return;
    this.maximizada = this.maximizada === id ? null : id;
    this.focar(id);
  }

  definirArranjo(nome) {
    if (!Janelas.ARRANJOS.includes(nome)) return;
    this._arranjo = nome;
    this.maximizada = null;
    this._gravar();
    this._arrumar();
  }

  // Esconde (true) ou mostra (false) todas as janelas, sem recarregar nenhuma: o portal
  // usa na pagina Inicio. Quem estava visivel volta como estava.
  esconder(sim) {
    this._escondido = !!sim;
    this._arrumar();
  }

  // Impoe um arranjo sem gravar (o portal usa no celular); null solta.
  forcarArranjo(nome) {
    this._forcado = nome;
    this._arrumar();
  }

  // ---- internos -----------------------------------------------------------------
  // A janela pertence ao grupo ativo? (sem grupo ativo, todas pertencem)
  _noGrupo(w) { return !this.grupoAtivo || w.grupo === this.grupoAtivo; }

  // A janela que assume o foco: a nao minimizada focada mais recentemente, de preferencia
  // no grupo ativo; se o grupo ficou sem janelas, a mais recente de qualquer grupo.
  _proxima() {
    const melhorDe = (serve) => {
      let melhor = null;
      for (const id of this._ordem) {
        const w = this._j[id];
        if (!w.min && serve(w) && (!melhor || w.z > this._j[melhor].z)) melhor = id;
      }
      return melhor;
    };
    return melhorDe((w) => this._noGrupo(w)) || melhorDe(() => true);
  }

  // O grupo ativo acaba junto com sua ultima janela: passa para o grupo da nova focada.
  _acompanharGrupo() {
    if (this.focada && this._j[this.focada] && this._j[this.focada].grupo) this.grupoAtivo = this._j[this.focada].grupo;
  }

  _pintarIcone(el, w) {
    el.style.background = w.cor;
    el.style.color = "#fff";
    el.innerHTML = w.icone || "";
  }

  _ler() {
    try { return JSON.parse(localStorage.getItem(this._chave)) || {}; } catch (e) { return {}; }
  }
  _gravar() {
    try { localStorage.setItem(this._chave, JSON.stringify({ arranjo: this._arranjo, soltas: this._soltas, pesos: this._pesos })); } catch (e) {}
  }

  // Coloca a janela em porcentagem da area, com 2 px de folga de cada lado.
  _pos(w, l, t, c, a) {
    const s = w.el.style;
    s.left = "calc(" + l + "% + 2px)"; s.top = "calc(" + t + "% + 2px)";
    s.width = "calc(" + c + "% - 4px)"; s.height = "calc(" + a + "% - 4px)";
  }

  // Aplica o arranjo: decide quem aparece e onde, e avisa quem mudou de visivel.
  _arrumar() {
    const modo = this.arranjo;
    const f = this._j[this.focada];
    if (!f || f.min || !this._noGrupo(f)) this.focada = this._proxima();
    const ativas = this._ordem.filter((id) => !this._j[id].min && this._noGrupo(this._j[id]));
    const max = this.maximizada && this._j[this.maximizada] && !this._j[this.maximizada].min ? this.maximizada : null;
    let vis;                       // ids que aparecem
    if (this._escondido) vis = [];
    else if (max) vis = [max];
    else if (modo === "abas") vis = this.focada ? [this.focada] : [];
    else vis = ativas;

    this._area.className = "jn-area jn-" + modo + (max || modo === "abas" ? " jn-cheia" : "") + (this._arrastando ? " jn-arrastando" : "");
    for (const d of this._divisorias) d.remove();
    this._divisorias = [];

    for (const id of this._ordem) {
      const w = this._j[id];
      const mostra = vis.includes(id);
      w.el.style.display = mostra ? "" : "none";
      w.el.classList.toggle("jn-foco", id === this.focada);
      w.el.classList.toggle("jn-maximizada", id === max);
      w.aba.style.display = this._noGrupo(w) ? "" : "none";   // a faixa mostra so as abas do grupo ativo
      w.aba.classList.toggle("jn-atual", id === this.focada && !w.min);
      w.aba.classList.toggle("jn-min", w.min);
      if (!mostra) continue;
      const i = vis.indexOf(id);
      if (max || modo === "abas") { this._pos(w, 0, 0, 100, 100); w.el.style.zIndex = 1; }
      else if (modo === "lado") this._lado(w, vis, i);
      else if (modo === "grade") this._grade(w, vis, i);
      else this._solta(w, vis, i);
    }
    // Estas funcoes de arranjo fazem 'vis.indexOf' em cada janela: sao poucas, nao pesa.
    if (!max && modo === "lado") this._criarDivisorias(vis);
    const semFaixa = this._opc.semFaixaEmAbas && modo === "abas";
    const noGrupo = this._ordem.some((id) => this._noGrupo(this._j[id]));
    this._faixa.style.display = noGrupo && !semFaixa && !this._escondido ? "" : "none";
    this._mais.style.display = this._opc.aoNova && this.grupoAtivo ? "" : "none";
    this._avisar(vis);
  }

  _lado(w, vis, i) {
    const soma = vis.reduce((s, id) => s + (this._pesos[id] || 1), 0);
    let antes = 0;
    for (let k = 0; k < i; k++) antes += this._pesos[vis[k]] || 1;
    this._pos(w, 100 * antes / soma, 0, 100 * (this._pesos[w.id] || 1) / soma, 100);
    w.el.style.zIndex = 1;
  }

  // Divisoria arrastavel entre cada par de colunas vizinhas.
  _criarDivisorias(vis) {
    const soma = vis.reduce((s, id) => s + (this._pesos[id] || 1), 0);
    let antes = 0;
    for (let k = 0; k < vis.length - 1; k++) {
      antes += this._pesos[vis[k]] || 1;
      const d = document.createElement("div");
      d.className = "jn-divisoria";
      d.style.left = "calc(" + (100 * antes / soma) + "% - 4px)";
      const a = vis[k], b = vis[k + 1];
      this._arrastar(d, null, "divisoria", { a, b, soma });
      this._area.appendChild(d);
      this._divisorias.push(d);
    }
  }

  // Grade automatica: colunas = teto da raiz; a ultima linha reparte a largura que sobra.
  _grade(w, vis, i) {
    const n = vis.length, cols = Math.ceil(Math.sqrt(n)), linhas = Math.ceil(n / cols);
    const l = Math.floor(i / cols), noFim = Math.min(cols, n - l * cols);
    this._pos(w, 100 * (i % cols) / noFim, 100 * l / linhas, 100 / noFim, 100 / linhas);
    w.el.style.zIndex = 1;
  }

  // Janelas soltas: posicao propria em px, em cascata da primeira vez.
  _solta(w, vis, i) {
    const A = this._area.clientWidth, H = this._area.clientHeight;
    // Area escondida (0 px): ainda nao da para medir; nao mexe nem grava a posicao.
    if (A < 1 || H < 1) { return; }
    let p = this._soltas[w.id];
    if (!p) {
      const c = Math.min(A, Math.max(320, Math.round(A * 0.6))), a = Math.min(H, Math.max(240, Math.round(H * 0.7)));
      p = this._soltas[w.id] = { x: 24 + 28 * (i % 6), y: 16 + 28 * (i % 6), l: c, a };
    }
    // Sempre ao alcance: nao deixa a janela sair da area (a janela do navegador pode ter encolhido).
    p.l = Math.min(p.l, A); p.a = Math.min(p.a, H);
    p.x = Math.max(0, Math.min(p.x, A - p.l)); p.y = Math.max(0, Math.min(p.y, H - p.a));
    const s = w.el.style;
    s.left = p.x + "px"; s.top = p.y + "px"; s.width = p.l + "px"; s.height = p.a + "px";
    s.zIndex = 10 + w.z;
  }

  // Novo tamanho de uma janela solta ao puxar o canto (dx, dy = quanto o ponteiro andou).
  // Normal: mantem a proporcao que a janela tinha ao comecar a puxar; usa a projecao do
  // movimento na diagonal da janela, entao o tamanho muda de forma continua.
  // Com Shift: livre (muda a proporcao). Minimo 320 px de largura; maximo a area.
  _tamanho(p, ini, dx, dy, livre) {
    const A = this._area.clientWidth, H = this._area.clientHeight;
    const larguraMin = Math.min(320, A);
    if (livre) {
      p.l = Math.min(A, Math.max(larguraMin, ini.l + dx));
      p.a = Math.min(H, Math.max(160, ini.a + dy));
      return;
    }
    const r = ini.l / ini.a;                                // proporcao largura/altura
    const l = ini.l + (dx * r + dy) / (r * r + 1) * r;      // projecao do movimento na diagonal
    p.l = Math.min(A, H * r, Math.max(larguraMin, l));      // o limite da area vem por ultimo
    p.a = p.l / r;
  }

  // Arrasta com mouse ou toque: "mover" e "tamanho" (arranjo soltas) e "divisoria" (lado).
  _arrastar(alca, w, tipo, dv) {
    alca.addEventListener("pointerdown", (e) => {
      if (e.target.closest(".jn-bt") || e.button > 0) return;
      const solta = this.arranjo === "soltas" && !this.maximizada;
      if (tipo !== "divisoria" && !solta) return;
      const p = w && this._soltas[w.id];
      const x0 = e.clientX, y0 = e.clientY, ini = p ? { ...p } : null;
      const pa = dv && this._pesos[dv.a] || 1, pb = dv && this._pesos[dv.b] || 1;
      // A divisoria e refeita a cada movimento: quem segura o ponteiro e a area, que fica.
      const alvo = tipo === "divisoria" ? this._area : alca;
      alvo.setPointerCapture(e.pointerId);
      this._arrastando = true;
      this._area.classList.add("jn-arrastando");   // o iframe nao rouba o movimento
      const mover = (m) => {
        const dx = m.clientX - x0, dy = m.clientY - y0;
        if (tipo === "mover") { p.x = ini.x + dx; p.y = ini.y + dy; }
        else if (tipo === "tamanho") this._tamanho(p, ini, dx, dy, m.shiftKey);
        else {
          // Passa peso de uma coluna para a vizinha, sem deixar nenhuma sumir.
          const t = pa + pb, d = dx / this._area.clientWidth * dv.soma;
          this._pesos[dv.a] = Math.min(t - 0.15, Math.max(0.15, pa + d));
          this._pesos[dv.b] = t - this._pesos[dv.a];
        }
        this._arrumar();
      };
      const fim = () => {
        alvo.removeEventListener("pointermove", mover);
        alvo.removeEventListener("pointerup", fim);
        alvo.removeEventListener("pointercancel", fim);
        this._arrastando = false;
        this._area.classList.remove("jn-arrastando");
        this._gravar();
      };
      alvo.addEventListener("pointermove", mover);
      alvo.addEventListener("pointerup", fim);
      alvo.addEventListener("pointercancel", fim);
      e.preventDefault();
    });
  }

  // Chama aoMudarVisibilidade so para quem mudou (o portal repassa ao app).
  _avisar(vis) {
    const cb = this._opc.aoMudarVisibilidade;
    for (const id of Object.keys(this._vistos)) {
      if (!this._j[id]) { delete this._vistos[id]; if (cb) cb(id, false); }   // fechada
    }
    for (const id of this._ordem) {
      const v = vis.includes(id);
      if (this._vistos[id] === v) continue;
      this._vistos[id] = v;
      if (cb) cb(id, v);
    }
  }

  // O CSS vem junto do script: uma pagina so precisa incluir tema.css e janelas.js.
  static _estilo() {
    if (document.getElementById("jn-estilo")) return;
    const s = document.createElement("style");
    s.id = "jn-estilo";
    s.textContent = `
.jn-raiz { display:flex; flex-direction:column; min-height:0; }
.jn-faixa { display:flex; gap:var(--esp-1); padding:var(--esp-1) var(--esp-2) 0; background:var(--superficie);
            border-bottom:1px solid var(--linha); overflow-x:auto; flex:none; }
.jn-aba { display:flex; align-items:center; gap:var(--esp-2); min-height:40px; max-width:200px; padding:0 var(--esp-2) 0 var(--esp-3);
          border-radius:var(--raio-p) var(--raio-p) 0 0; color:var(--texto-2); cursor:pointer; white-space:nowrap; }
.jn-aba:hover { background:var(--superficie-alta); }
.jn-aba.jn-atual { background:var(--fundo); color:var(--texto); box-shadow:inset 0 2px 0 var(--destaque); }
.jn-aba.jn-min { opacity:.55; }
.jn-mais { align-self:center; margin-left:var(--esp-1); }
.jn-aba .jn-nome, .jn-titulo .jn-nome { flex:1; min-width:0; overflow:hidden; text-overflow:ellipsis; }
.jn-ic { width:20px; height:20px; border-radius:6px; flex:none; display:flex; align-items:center; justify-content:center; }
.jn-ic svg { width:14px; height:14px; fill:none; stroke:#fff; stroke-width:2; stroke-linecap:round; stroke-linejoin:round; }
.jn-bt { width:28px; height:28px; padding:0; border:0; border-radius:var(--raio-p); background:transparent; color:var(--texto-2);
         cursor:pointer; display:flex; align-items:center; justify-content:center; flex:none; }
.jn-bt:hover { background:var(--linha); color:var(--texto); }
.jn-fechar:hover { background:var(--perigo); color:var(--sobre-destaque); }
.jn-bt svg { width:12px; height:12px; fill:none; stroke:currentColor; stroke-width:1.6; stroke-linecap:round; }
.jn-area { position:relative; flex:1; min-height:0; overflow:hidden; background:var(--fundo); }
.jn-janela { position:absolute; display:flex; flex-direction:column; background:var(--superficie);
             border:1px solid var(--linha); border-radius:var(--raio-m); overflow:hidden; }
.jn-janela.jn-foco { border-color:var(--destaque); }
.jn-titulo { display:flex; align-items:center; gap:var(--esp-2); height:36px; padding:0 var(--esp-2) 0 var(--esp-3); flex:none;
             background:var(--superficie-alta); font-size:13px; touch-action:none; user-select:none; }
.jn-soltas .jn-titulo { cursor:move; }
.jn-corpo { flex:1; min-height:0; position:relative; background:var(--fundo); }
.jn-corpo > * { position:absolute; inset:0; width:100%; height:100%; border:0; }
.jn-cheia .jn-janela { border-radius:0; border:0; }
.jn-cheia.jn-abas .jn-titulo { display:none; }
.jn-canto { display:none; position:absolute; right:0; bottom:0; width:20px; height:20px; cursor:nwse-resize; touch-action:none;
            background:linear-gradient(135deg, transparent 55%, var(--texto-3) 55%, var(--texto-3) 62%, transparent 62%, transparent 76%, var(--texto-3) 76%, var(--texto-3) 83%, transparent 83%); }
.jn-soltas:not(.jn-cheia) .jn-canto { display:block; }
.jn-divisoria { position:absolute; top:0; bottom:0; width:8px; z-index:5; cursor:col-resize; touch-action:none; }
.jn-divisoria:hover { background:var(--destaque-suave); }
.jn-arrastando iframe { pointer-events:none; }
@media (max-width:720px) { .jn-aba { max-width:140px; } }
`;
    document.head.appendChild(s);
  }
}
Janelas.ARRANJOS = ["abas", "lado", "grade", "soltas"];
