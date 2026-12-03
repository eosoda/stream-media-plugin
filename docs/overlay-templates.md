# Guia de Especificação de Templates de Overlay (GC) — StreamMedia Engine

Este documento define o **contrato técnico completo** para criar, clonar, validar e cadastrar **Templates de Overlay** (Lower Thirds, GCs de jornalismo, placares, créditos, tarjas) no **StreamMedia Engine**.

Ele foi escrito para servir tanto a desenvolvedores humanos quanto a **Agent Harnesses** (agentes de código/design) que precisem gerar ou clonar templates 100% compatíveis com o plugin, sem erros de integração.

---

## 1. Visão Geral da Arquitetura

Um Template de Overlay do StreamMedia Engine é **1 único arquivo `.html` autocontido** composto por:

1. **Manifesto JSON embutido** (`<script type="application/json" id="sm-template-manifest">`) — lido automaticamente pelo plugin em C++ ao descobrir templates em `data/templates/` ou ao cadastrar/recarregar um `.html` no *Gerenciador de Templates de Overlay*.
2. **Camada visual HTML + CSS** — desenhada para canvas transparente `1920 × 1080` (com área segura de TV/broadcast), 100% offline (sem CDNs externos) e animações aceleradas por GPU (`transform`, `opacity`).
3. **Listener de runtime (`window.addEventListener("streammedia:template", ...)`)** — recebe atualizações instantâneas sem recarregar a página, gerenciando cada campo (*slot*) de forma independente (entrada, troca suave de texto, saída).
4. **Modo Preview standalone (`!window.obsstudio || ?preview=1`)** — painel de teste embutido que só aparece fora do OBS (ao abrir o `.html` no Chrome/Edge) para validação visual humana ou por agentes.

> **Template base de referência no repositório:** [`data/templates/news-gc-lower-third.html`](../data/templates/news-gc-lower-third.html)

---

## 2. Contrato do Manifesto (`sm-template-manifest`)

Inclua exatamente um bloco `<script type="application/json" id="sm-template-manifest">` no `<head>` do arquivo `.html`. O parser nativo do plugin (`src/overlay/overlay-template.cpp`) lê este bloco diretamente do disco.

### 2.1 Schema JSON Completo

```json
{
  "id": "custom_meu_gc_noticias",
  "name": "Meu GC Notícias — Entrevistado & Matéria",
  "description": "Descrição curta exibida no Gerenciador de Templates.",
  "version": "1.0.0",
  "author": "Seu Nome / Equipe",
  "defaultStartBehavior": "manual",
  "defaultAutoHideSec": 0,
  "defaultHideOnStop": true,
  "slots": [
    {
      "key": "entrevistado",
      "label": "Entrevistado",
      "displayFormat": "{nome} — {profissao}",
      "allowMultiple": true,
      "clearable": true,
      "subfields": [
        {
          "key": "nome",
          "label": "Nome",
          "type": "text",
          "placeholder": "Ex: José Silva",
          "default": "",
          "required": true
        },
        {
          "key": "profissao",
          "label": "Profissão / Cargo",
          "type": "text",
          "placeholder": "Ex: Pedreiro",
          "default": "",
          "required": false
        }
      ]
    },
    {
      "key": "materia",
      "label": "Título da Matéria",
      "displayFormat": "{titulo}",
      "allowMultiple": true,
      "clearable": true,
      "subfields": [
        {
          "key": "titulo",
          "label": "Título da Matéria",
          "type": "text",
          "placeholder": "Ex: Como é o trabalho de um pedreiro",
          "default": "",
          "required": true
        },
        {
          "key": "chapeu",
          "label": "Chapéu / Editorial (opcional)",
          "type": "text",
          "placeholder": "Ex: REPORTAGEM ESPECIAL",
          "default": "",
          "required": false
        }
      ]
    }
  ],
  "options": [
    {
      "key": "accentColor",
      "label": "Cor de destaque",
      "type": "color",
      "default": "#2563eb"
    },
    {
      "key": "align",
      "label": "Alinhamento",
      "type": "select",
      "default": "left",
      "options": [
        { "value": "left", "label": "Esquerda" },
        { "value": "right", "label": "Direita" }
      ]
    },
    {
      "key": "scale",
      "label": "Escala",
      "type": "select",
      "default": "1.0",
      "options": [
        { "value": "0.85", "label": "85%" },
        { "value": "1.0", "label": "100%" },
        { "value": "1.15", "label": "115%" }
      ]
    }
  ]
}
```

### 2.2 Referência de Campos do Manifesto

| Propriedade | Tipo | Obrigatório | Descrição |
|---|---|---|---|
| `id` | `string` | Sim | Identificador único e estável (snake_case ASCII, ex: `custom_esportes_placar`). **Nunca** reutilize `builtin_news_gc_lower_third` em clones. |
| `name` | `string` | Sim | Nome exibido nos seletores da Fonte, do Item e do Gerenciador de Templates. |
| `description` | `string` | Não | Descrição breve do layout e uso. |
| `version` | `string` | Não | Versão SemVer (`"1.0.0"`). |
| `author` | `string` | Não | Autor ou organização. |
| `defaultStartBehavior` | `string` | Não | Comportamento padrão ao iniciar vídeo: `"manual"` *(padrão seguro)*, `"auto_show"` ou `"on_cue"`. |
| `defaultAutoHideSec` | `number` | Não | Auto-ocultar em segundos (`0` = permanece até clicar ou parar o vídeo). |
| `defaultHideOnStop` | `boolean` | Não | Se `true` *(padrão)*, limpa/oculta os slots quando o vídeo para ou termina. |
| `slots` | `array` | Sim | Lista de campos dinâmicos independentes. Cada slot aceita múltiplos registros na UI e links bidirecionais entre si. |
| `options` | `array` | Não | Opções visuais globais do template (herdadas de Manifesto → Fonte/Cena → Item da playlist). |

### 2.3 Tipos de Subcampo (`type`) Suportados pela UI

| `type` | Controle gerado na UI Qt6 | Valor entregue no evento JS |
|---|---|---|
| `"text"` | `QLineEdit` com `placeholder` | `string` UTF-8 |
| `"counter"` | Controle numérico (`-1` / valor / `+1`) na Overlay Dock e Web Remote (`AdjustOverlayCounter`) | `string` inteira (ex.: `"2"`) |
| `"timer"` | Barra ao vivo (`▶`/`⏸`/`↺`) sincronizada a `250 ms` na Overlay Dock e Web Remote (`ControlOverlayTimer`) | `string` no formato canônico `"base_sec\|running\|direction\|started_epoch_ms"` (ex.: `"2715\|0\|up\|0"`) |
| `"color"` | `QLineEdit` + botão seletor de cor (`QColorDialog`) | `string` hex (`"#2563eb"`) |
| `"image"` | `QLineEdit` + botão `Procurar...` (arquivo local ou URL) | `string` caminho ou URL |
| `"bool"` | `QCheckBox` | `"true"` ou `"false"` |
| `"select"` | `QComboBox` preenchido por `options` (`{"value","label"}` ou `"valor\|Rótulo"`) | `string` do `value` selecionado |

### 2.4 Compatibilidade Não-Destrutiva ao Clonar / Trocar Template

Os dados cadastrados pelo usuário em cada mídia são armazenados por **`slot.key`** e **`subfield.key`**.
- **Regra de ouro ao criar variações visuais de um template existente:** mantenha exatamente os mesmos `slot.key` (ex.: `"entrevistado"`, `"materia"`) e `subfield.key` (ex.: `"nome"`, `"profissao"`, `"titulo"`, `"chapeu"`). Assim, quando o operador trocar o *Template Padrão da Fonte/Cena* pelo seu clone visual, **todos os dados já cadastrados em todas as mídias continuarão funcionando automaticamente sem perda**.

---

## 3. Contrato de Eventos JavaScript em Runtime

### 3.1 Evento Principal: `streammedia:template`

Enviado pelo plugin via `obs-browser` (`javascript_event`) sempre que:
- O operador clica em um botão de registro no card expandido da Dock ou no Painel Web Remoto;
- Um vídeo inicia (`auto_show`), atinge o `Cue Point` (`on_cue`), ou para (`hide_on_stop`);
- O operador alterna `🔗 Links` ou clica em `Ocultar`;
- A página HTML termina de carregar ou é recarregada (o plugin reenvia o último estado em ~250 ms e ~800 ms com o mesmo `revision` para garantir entrega pós-load no CEF).

#### Estrutura JSON de `ev.detail`

```json
{
  "revision": 7,
  "templateId": "builtin_news_gc_lower_third",
  "itemId": "uuid-do-item-ou-vazio-se-cena",
  "active": true,
  "inProgram": true,
  "linksEnabled": true,
  "options": {
    "accentColor": "#2563eb",
    "align": "left",
    "scale": "1.0",
    "style": "broadcast"
  },
  "slots": {
    "entrevistado": {
      "visible": true,
      "entryId": "uuid-entry-1",
      "label": "José — Pedreiro",
      "values": {
        "nome": "José",
        "profissao": "Pedreiro"
      }
    },
    "materia": {
      "visible": true,
      "entryId": "uuid-entry-2",
      "label": "Como é o trabalho de um pedreiro",
      "values": {
        "titulo": "Como é o trabalho de um pedreiro",
        "chapeu": "REPORTAGEM"
      }
    }
  }
}
```

#### Regras Obrigatórias do Listener JS

1. **Deduplicação por `revision`:** Guarde `lastRevision` em memória. Se `detail.revision === lastRevision`, retorne imediatamente para não disparar animações duplicadas durante o replay pós-load.
2. **Checagem de `detail.active === false`:** Quando `active` for `false`, anime a saída de **todos** os slots suavemente.
3. **Independência total por slot:** Cada slot tem seu próprio booleano `slots[key].visible`.
   - `visible === true` + conteúdo não-vazio → entra suavemente (ou faz transição de troca se já estava visível com outro texto).
   - `visible === false` → anima a saída apenas desse slot, **sem** fechar ou piscar os demais slots!
4. **Segurança (XSS):** Sempre escreva textos com `element.textContent = ...` (nunca `innerHTML` com valores vindos de `values`).
5. **Helper para automação/testes:** Exponha `window.__smApplyTemplateState = handleTemplateEvent;` para que testes automatizados ou harnesses consigam injetar estados diretamente via DevTools/Playwright.

### 3.2 Eventos Complementares (já existentes no Browser Layer)

Seu template também pode escutar opcionalmente os eventos nativos da reprodução de vídeo:
- `streammedia:state` — mudanças de estado do vídeo (`PLAYING`, `PAUSED`, `STOPPED`, `ENDED`), `title`, `note`, `colorHex`, `inProgram`, `nextTitle`.
- `streammedia:time` — atualização a cada ~250 ms (`positionMs`, `durationMs`, `remainingMs`, `progress`).
- `streammedia:cue` — disparo único ao atingir `cue_remaining_ms`.

Consulte [`docs/api-and-integrations.md`](api-and-integrations.md) para o schema detalhado desses eventos.

---

## 4. Regras Obrigatórias para OBS / CEF / Broadcast

Todo template criado manualmente ou por um Agent Harness deve respeitar estas regras:

1. **Fundo 100% transparente no OBS:** `html, body { background: transparent; overflow: hidden; }` (só aplique fundo de contraste quando estiver no Modo Preview fora do OBS!).
2. **Offline-first (Zero CDN):** Nunca dependa de Google Fonts, Tailwind CDN, FontAwesome CDN ou imagens remotas que possam falhar em redes de produção sem internet. Use pilhas de fontes de sistema (`"Segoe UI", "Inter", system-ui, sans-serif`) ou SVG inline.
3. **Canvas base `1920 × 1080` e Área Segura:** Posicione elementos respeitando margens mínimas de `56–72 px` horizontais e `54–64 px` verticais, com `max-width` e `text-overflow: ellipsis` para títulos longos nunca quebrarem o layout.
4. **Animações GPU suaves:** Anime apenas `transform` (`translate3d`, `scale`), `opacity` e `grid-template-rows` com curvas `cubic-bezier(0.22, 1, 0.36, 1)`. Evite animar `top`/`left`/`width`/`height` diretamente.
5. **Troca de texto sem piscar (Cross-swap):** Quando um slot já está visível e o operador troca de `José — Pedreiro` para `Ricardo — Ajudante de pedreiro`, faça um fade/slide rápido (~160–200 ms) no container interno de texto mantendo a moldura do card estável.
6. **Modo Preview obrigatório fora do OBS:**
   ```javascript
   const params = new URLSearchParams(window.location.search);
   const isPreview = !window.obsstudio || params.get("preview") === "1";
   ```
   No Modo Preview, exiba uma barra de teste discreta (canto superior direito) com dados de exemplo realistas e botões para testar cada slot, links e `Ocultar Tudo`. Dentro do OBS (`window.obsstudio` definido e sem `?preview=1`), a barra **nunca** deve aparecer.

---

## 5. Skeleton Mínimo Copiável (Starter para Agent Harness)

```html
<!DOCTYPE html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Meu Template StreamMedia</title>
<script type="application/json" id="sm-template-manifest">
{
  "id": "custom_starter_template",
  "name": "Template Starter — 2 Campos",
  "description": "Esqueleto mínimo compatível com StreamMedia Engine.",
  "version": "1.0.0",
  "author": "Custom",
  "defaultStartBehavior": "manual",
  "defaultAutoHideSec": 0,
  "defaultHideOnStop": true,
  "slots": [
    {
      "key": "entrevistado",
      "label": "Entrevistado",
      "displayFormat": "{nome} — {profissao}",
      "subfields": [
        { "key": "nome", "label": "Nome", "type": "text", "required": true },
        { "key": "profissao", "label": "Profissão", "type": "text", "required": false }
      ]
    },
    {
      "key": "materia",
      "label": "Matéria",
      "displayFormat": "{titulo}",
      "subfields": [
        { "key": "titulo", "label": "Título", "type": "text", "required": true }
      ]
    }
  ],
  "options": [
    { "key": "accentColor", "label": "Cor de destaque", "type": "color", "default": "#2563eb" }
  ]
}
</script>
<style>
  * { box-sizing: border-box; margin: 0; padding: 0; }
  html, body { width: 100%; height: 100%; background: transparent; overflow: hidden; font-family: "Segoe UI", sans-serif; }
  :root { --accent: #2563eb; }
  .stage { position: fixed; left: 72px; bottom: 64px; display: flex; flex-direction: column; gap: 10px; pointer-events: none; }
  .box { background: rgba(11, 16, 27, 0.9); color: #f8fafc; border-left: 6px solid var(--accent); border-radius: 8px; padding: 14px 22px; opacity: 0; transform: translate3d(-32px, 0, 0); transition: opacity 300ms ease, transform 360ms cubic-bezier(0.22, 1, 0.36, 1); }
  .box.visible { opacity: 1; transform: translate3d(0, 0, 0); }
</style>
</head>
<body>
  <div class="stage">
    <div id="boxPerson" class="box"><div id="elNome"></div><div id="elProf"></div></div>
    <div id="boxMateria" class="box"><div id="elTitulo"></div></div>
  </div>
<script>
(() => {
  let lastRev = -1;
  const boxPerson = document.getElementById("boxPerson");
  const elNome = document.getElementById("elNome");
  const elProf = document.getElementById("elProf");
  const boxMateria = document.getElementById("boxMateria");
  const elTitulo = document.getElementById("elTitulo");

  function applyState(d) {
    if (!d || typeof d !== "object") return;
    if (typeof d.revision === "number" && d.revision === lastRev) return;
    if (typeof d.revision === "number") lastRev = d.revision;
    if (d.options && d.options.accentColor) {
      document.documentElement.style.setProperty("--accent", String(d.options.accentColor));
    }
    const active = d.active !== false;
    const p = (d.slots && d.slots.entrevistado) || null;
    const m = (d.slots && d.slots.materia) || null;

    if (active && p && p.visible && p.values && (p.values.nome || p.values.profissao)) {
      elNome.textContent = p.values.nome || "";
      elProf.textContent = p.values.profissao || "";
      boxPerson.classList.add("visible");
    } else {
      boxPerson.classList.remove("visible");
    }

    if (active && m && m.visible && m.values && m.values.titulo) {
      elTitulo.textContent = m.values.titulo || "";
      boxMateria.classList.add("visible");
    } else {
      boxMateria.classList.remove("visible");
    }
  }

  window.addEventListener("streammedia:template", (ev) => applyState(ev.detail));
  window.__smApplyTemplateState = applyState;
})();
</script>
</body>
</html>
```

---

## 6. Checklist de Validação para Agent Harness (Criação ou Clonagem)

Antes de entregar um template novo ou clonado ao usuário, valide todos os itens abaixo:

- [ ] **Arquivo único `.html` UTF-8** sem dependências externas (zero `<link href="http...">` ou `<script src="http...">`).
- [ ] **Bloco `<script type="application/json" id="sm-template-manifest">`** contém JSON estritamente válido (sem comentários nem vírgulas sobrando).
- [ ] **`id` único** (se clonou `news-gc-lower-third.html`, altere `"id"` e `"name"` no manifesto).
- [ ] **Chaves de slots/subcampos consistentes:** todo `slot.key` e `subfield.key` declarado no manifesto é lido exatamente com o mesmo nome dentro do handler de `streammedia:template`.
- [ ] **Deduplicação por `revision`** implementada no handler JS.
- [ ] **Independência de slots:** testar exibir apenas Slot 1, apenas Slot 2, ambos juntos, trocar texto de Slot 1 com Slot 2 aberto, e ocultar todos (`active: false`).
- [ ] **Texto seguro:** nenhum uso de `innerHTML` com campos dinâmicos (usar sempre `textContent`).
- [ ] **Transparência no OBS:** `body` é transparente por padrão; classe de fundo de preview só é aplicada quando `!window.obsstudio || ?preview=1`.
- [ ] **Como cadastrar ou editar no plugin:**
  - *Template Studio v2 (Web — Broadcast Pro):* abra pelo menu `⋯ → Ferramentas → Abrir Template Studio (Web)...`, pela `Overlay Dock` (`Studio`) ou no *Gerenciador de Templates* (`Criar no Studio...` / `Editar no Studio...`). Suporta criação visual em `1920 × 1080`, animações **Stagger** em cascata por elemento (`staggerMs` + `exitStaggerMode`), **Brand Kit** 100% offline (paletas, logos em Data URI e fontes Base64 `@font-face`), widgets `"counter"` e `"timer"` (preset *Placar + Cronômetro Ao Vivo*), **Live Preview** não-destrutivo direto na cena do OBS sem salvar (`Preview no OBS`), validador de contrato e hot-reload ao salvar.
  - *Template do usuário:* abrir na Dock `⋯ → Templates de Overlay (GC)... → + Cadastrar HTML...` e selecionar o `.html` (se editar o manifesto depois, clique em *Recarregar manifesto*).
  - *Template nativo no repositório:* salvar em `data/templates/<nome>.html` — o plugin descobre automaticamente no carregamento sem recompilar C++.
