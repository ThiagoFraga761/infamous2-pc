# Tela dividida (uma view por jogador): viabilidade e desenho

Estático (`work/tools/re/who.py -d`, `work/runs/re/*.json`) + leitura **só leitura** de `/proc/<pid>/mem`
(sessão de 12/11 ~16:10, pid 786589, `coop-stream.sh`, h1 = `0x493D5EA0`, view padrão = `0x49291680`;
o processo fechou sozinho no fim da análise, antes da leitura de `0xA3146C`).
Nada foi escrito no processo, nada foi compilado, morto ou reiniciado. Endereços de guest, big-endian.
Complementa `FEASIBILITY.md`, `CLONE_LOCOMOTION.md` §5a, `CLONE_RUN.md`, `CLONE_PROBLEMS.md` §5.

Legenda: **[código]** = li a instrução / o dado; **[medido]** = lido do jogo rodando;
**[palpite]** = hipótese, sempre com a leitura ou o teste que decide.

---

## 0. Veredito

**Viável, e mais barato do que o ROADMAP supunha.** O motor já é multi-view por dentro:

1. Cada controle tem uma **lista de views** (`pad+0x67C`), e `CView.joyid` (+0x30C) registra a view
   num pad. A direção do stick do herói (`CPo::get_VIEW`) **e** o stick de câmera (`CCmInterpolated::vf44`)
   saem da view do pad do dono [código]. Hoje só o pad 0 tem view [medido].
2. O driver de render do quadro (`func_002D07CC`) **percorre uma lista de views** (`0xA32EC0`), lança uma
   consulta de visibilidade por view e renderiza cada uma (`func_002D7204`) [código]. A lista tem 1 entrada
   hoje, array com capacidade 8 [medido]. O walker de cena `bc11` já é "um job por view" (câmera, sombras,
   reflexo; `rpi/job-bc11-native/RESEARCH.md`), com LOD pela distância à câmera **daquela** view [código].
3. A câmera (`CCmStandard`) segue um **sujeito em `+0x11C`** (hoje h1) e aponta para a sua view em
   `+0x108` [medido]. `CPo::vf75` cria uma câmera com sujeito = o objeto [código].

O que é de **uma** view só: sombras, luzes com sombra e reflexo da água são calculados para a **cabeça**
da lista; vários sistemas leem a view padrão `[0xA32EB8]`; os alvos de render (G-buffer, pós) são os
mesmos para toda view do tipo 0. Por isso o caminho recomendado é **A-alt** (seção 5): um quadro para
cada jogador, alternando, compositado em metades pelo backend. Custo de CPU/GPU quase zero a mais, cada
metade a fps/2 (60 com 120 sem limite; 30 com o limite de 60, que é o fps original do PS3).

| Opção | Esforço | Risco | Custo de fps | Nota |
|---|---|---|---|---|
| **A-alt** view 2 + quadros alternados + composição no backend | médio | médio | ~0 (cada metade a fps/2) | **recomendada** |
| A-dual duas views no mesmo quadro | alto | alto | x1,6..1,9 [palpite] | só depois de E2; precisa cortar alvos/sombras por view |
| C duas instâncias + `coop_net`, janelas lado a lado | baixo (tela) / alto (jogo) | baixo | 2 processos em 8C/16T | dois mundos divergentes, só "fantasmas" |
| B reenviar o stream do RSX com outra câmera | alto | **inviável** | x2 no RSX | MVP pré-multiplicado por draw no SPU; culling/LOD/Edge do P1 |

---

## 1. Sistema de câmera

### 1.1 Classes [código]

| Classe | id | O que é |
|---|---|---|
| `CView` (vtable 0x8F0FD0, Create 0x6B3A54, ctor 0x440208) | 240 | o ponto de vista renderizado: matriz/olho (+0x70..+0xA0), FOV +0x29C, aspecto +0x2A4, tangentes +0x2A8/+0x2AC, projeção +0xF0, `joyid` +0x30C, `CAMERA` +0x318. Objeto **grande**: tem a consulta de visibilidade embutida em `+0x800` (campos até `+0x800+0x3F88`) e um vetor em `+0x89F0` |
| `CViewReflection` 243, `CViewShadowMap` 242, `CViewOrthogonal` 241 | | filhas de `CView`: reflexo da água, mapas de sombra, ortogonal |
| `CCm` 177 e filhas `CCmStandard` 180, `CCmSnipe` 184, `CCmAnimated` 181 (cutscene), `CCmInterpolated` 182, `CCmManual`, `CCmFixed`, `CCmKeyed`, `CCmEditor` 186, `CCmPanHandle` 179 | | controladores de câmera (`CXoSolve`): calculam o olho e escrevem na view |
| `CCameraDriver` 144, `CCameraVolume` 172, `CPointOfInterestVolume` | | gatilhos de nível que trocam/ajustam a câmera; leem o herói global `0xA011A4` (`CLONE_PROBLEMS.md` §5.1) |

Ligações:

- `CCm+0x108` = view da câmera; `func_00086B20(cam r3, view r4)` desliga da view antiga (`func_000869B0`
  -> `func_0043DE1C`), grava `+0x108` e chama `func_0043E318(view, cam)` (pilha de câmeras da view;
  `func_0043F08C`/`func_0043F208` leem a atual/anterior) [código].
- `CCmStandard+0x11C` = sujeito seguido. Escrito por `func_00076D14` (só `stw r4,0x11C(r3)`), chamado por
  `CPo::vf75` 0x28FB0C, que **cria uma câmera** (bloco de spawn + `func_001B2494`) e põe o sujeito = o
  `CPo` (slot 75 de `CHero`, `CNpc`, `CStep`, `CPo`...). `CCmStandard::vf19` zera `+0x11C`.
  `func_00077CB0` (chamado por `vf43`/`vf44`) compara `+0x11C` com o herói global [código].
- `+0x114` = `CCameraVolume` atual da câmera [medido: `0x450FB4D0`].

Medido na câmera viva (`0x4949EB60`, `CCmStandard`): `+0x108 = 0x49291680` (a view padrão),
`+0x114 = CCameraVolume`, `+0x11C = 0x493D5EA0` (h1).

### 1.2 Como a view ativa é escolhida [código + medido]

- **Por pad.** `pad = 0xA058D0 + joyid*0x690`; `pad+0x67C/+0x680` = cabeça/cauda de uma lista dupla de
  views (elo `view+0x310/+0x314`). `CView::set_joyid` 0x43E250 tira a view do pad antigo (`func_00189EB0`)
  e põe no novo (`func_00189DF8`). `func_001895E4(pad)` devolve a primeira; `func_00189C64(joyid)` faz
  `joyid == -1 -> [0xA32EB8]`.
- **View padrão** `[0xA32EB8]` = `[0xA26C80 + 0xC238]` (gerente de render `0xA26C80`). Escrita só por
  `func_002CFF24` (sai na hora se `[mgr+0xA7EC] != 0`): bloco de spawn com `+0x10 = 477`, `func_001B2494(bloco, 0, 0)` -> view nova, guarda com
  refcount em `+0xC238` e chama `set_joyid(view, 0)`. Chamado por `func_002D07CC` (render), `func_00365778`
  e `func_0036DA60` (troca de modo/nível).
- Medido: pad 0 -> `0x49291680`; pad 1 -> **0** (por isso o clone usa a view padrão, `CLONE_LOCOMOTION.md`
  §5a); view padrão = a mesma `0x49291680`, `joyid 0`.
- **Stick do herói:** `CPo::get_VIEW` 0x28FFD0 -> view do pad do `joyid` do dono, senão `[0xA32EB8]`.
- **Stick da câmera:** `CCmInterpolated::vf44` 0x8DA8C lê `pad = 0xA058D0 + [cam+0x108]+0x30C * 0x690`,
  ou seja **o pad da view da câmera**, não o pad 0 fixo (corrige `CLONE_SKILLS.md` §5, linha "Câmera").
  `CCmStandard::vf44` não foi lido até o stick [lacuna, ver E1].

### 1.3 Suporte nativo a várias views

Tudo aponta para um motor que nasceu com "uma view por jogador local" (a SDK da Sucker Punch tem
lista de views por pad e lista de views de render), mas o jogo só usa uma:

| Indício | Status |
|---|---|
| Lista de views por pad + `CView.joyid` exposto ao script | código |
| Stick de câmera e de movimento resolvidos pela view do pad | código |
| Lista de views de render `0xA32EC0` percorrida pelo driver do quadro; array `0xA3326C` cap. 8 | código; 1 entrada [medido] |
| Walker de cena por view, LOD por view | código (`bc11`) |
| Picture-in-picture, tela dividida, "player 2" em string/símbolo | **nada achado** (`who.py -s 'Split|Viewport|PIP|picture'`: só `CSplitter`, `CMissile.SPLIT_*`) |
| Câmeras de debug/editor | `CCmEditor` 186 e `CCmManual` 178 existem (modo editor) |
| Cutscene | `CCmAnimated` (o `SetFov` wrap já a distingue por `lr`) |

---

## 2. Como um quadro é montado

### 2.1 Driver de render `func_002D07CC` (r31 = gerente `0xA26C80`) [código]

Chamado por `func_001DB544` (quadro do jogo), logo depois de `func_002A64E4` (0x1DB7A4 e 0x1DB7BC).

```
func_002CFF24(mgr)                      ; garante a view padrão
para cada view v em [mgr+0xC240] (elo v+0x2F4):            ; laço A
    func_00207948(v+0x8800); func_002D6428(v)
    func_00443404(v+0x800, flags & 5, 0)                    ; consulta de visibilidade -> jobs SPU (bc11...)
cab = [mgr+0xC240]                                          ; só a CABEÇA:
    func_002DD6E4(0xA20CD0, cab)        ; sombras: CViewShadowMap (func_002DA410 compara com o herói global), cada uma via func_002D7A04 -> func_002D7204
    func_000E7A08(0x9D6010, cab)        ; luzes com sombra (CLight::set_USE_SHADOW_CASTER_LIST)
    func_0044F7C4(0xABDB00, cab)        ; reflexo: CViewReflection (visibilidade própria + func_0044E738 -> func_002D7204)
func_002D5854(mgr+0xC300)               ; lê [0xA32EB8]
para cada view v na lista:                                  ; laço B
    func_002D7204(mgr+0xC300, v)        ; tipo pelo v+0x288: bit0 -> 0, bit1 -> 2, bit2 -> 3; slot em 0xA20F90 (passo 0xBD0);
                                        ; func_002D5C34 monta; func_002D4DCC envia (ou adia na lista 0xA32EC8/CC, elo +0x2FC)
```

Medido: view padrão `+0x288 = 0x29` (tipo 0 = cena principal); `CViewReflection 0x492A5200`
`+0x288 = 0x4` (tipo 3), fora da lista, guardada em `0xABDB00+0x14` ao lado da view padrão (`+0x10`).
Slots de passe `0xA20F90 + k*0xBD0 + 0x7E0`: contagens `0xCE, 0x40, 0x11, 0xC` para k = 0..3.

### 2.2 Centrado em quem

| Sistema | Centro | Status |
|---|---|---|
| Culling (4 planos de frustum + BSP de oclusores), LOD (7 raios) | câmera da view do job | código (`bc11` header +0x00) |
| Sombras, luzes com sombra, reflexo | cabeça da lista de render | código |
| Vetor publicado por quadro (`func_002A64E4`: `[0xA32EB8]+0x89F0` -> bloco do sistema de jobs `0xA009D0`) | view padrão; medido = olho da câmera | código / **[palpite]** que é foco de streaming/LOD |
| `CPedSpawner.USE_CAMERA_VIEW`, `CParkedAutoManager.USE_CAMERA_VIEW` | view da câmera | código (membros) |
| Câmera, volumes de câmera, IA, missão, parkour, dano | herói global `0xA011A4` | código (`CLONE_PROBLEMS.md` §5.1) |
| Sítios de streaming `CProxySiteTriggerable` (`TRIGGER_OBJECT`, `TRIGGER_RADIUS`) | objeto gatilho, por sítio | código nos membros; quem é o gatilho: **[palpite] h1** |

### 2.3 Custo de renderizar duas vezes (dos números que já existem)

| Fonte | Número |
|---|---|
| Área pesada, ~9 mil draws, sem limite | 107,7 fps; main, RSX, gravação e SPUs em 85..91% (README, ROADMAP) |
| New Marais | limitado por vazão de SPU; job code ~50% do SPU: geometria `6d1c` 16%, `ec5f` 8%, `bc11` 8% (NOTES) |
| Vista de longe | 40..55 fps, main 99..100%, 10..15 mil draws (`rpi/decomp-scene/REQUEST.md`) |

Por view, dobram: walker `bc11` + `0x85EE00`, lista de render `ec5f`, geometria Edge, custo por draw da
thread do RSX e da gravação Vulkan, e o trecho de PPU de `func_002D5C34`. Não dobram: lógica, IA,
física, script, áudio. **[palpite]** A-dual custa x1,6..1,9 no quadro: área pesada ~55..65 fps sem limite,
sem segurar 60; vista de longe abaixo de 30. **E2 mede.** GPU: com cada view em meia tela (seção 5.3) o
custo por pixel fica igual e a geometria dobra.

---

## 3. Opções

### A. Nível de motor: segunda `CView` + segunda câmera

Peças comuns a A-alt e A-dual (tudo no ponto limpo do `puppet_tick` do `coop.c`, padrão `make_clone`,
cada chamada nova com seu `coop_call_*` em `main.cpp`):

| # | Passo | Chamada | Nota |
|---|---|---|---|
| A1 | criar a view 2 | repetir o miolo de `func_002CFF24` **sem** gravar `+0xC238`: bloco de spawn (`classinfo<CBasic>` alocador `[0x9634E0]`), `+0x10 = 477`, `func_001B2494(bloco, 0, 0)`, `func_001B2624(bloco)` | [palpite]: o mesmo bloco cria uma view nova a cada chamada. Decide: E1 lê a vtable 0x8F0FD0 e endereço diferente da padrão |
| A2 | registrar no pad 1 | `CView::set_joyid(v2, 1)` 0x43E250 | o clone já tem `joyid = 1` e `+0x2B4` no pad 1: `get_VIEW` passa a devolver `v2` sozinho [código] |
| A3 | câmera do P2 | `CPo::vf75(clone)` 0x28FB0C -> `cam2` com `+0x11C = clone`; `func_00086B20(cam2, v2)` | [palpite]: o bloco de `vf75` gera um `CCmStandard`; decide: vtable 0x8D7F18 |
| A4 | fora da lista de render (A-alt) | se `v2+0x2CA != 0` depois do spawn, a `CView::vf17` já a pôs em `0xA32EC0`: tirar com `func_0035EA8C(0xA26C80, v2)` ou zerar `+0x2CA` antes de entrar no mundo | [código] no `vf17`; o valor que o spawn deixa em `+0x2CA`: E1 |
| A5 | aspecto/FOV por view | o wrap do `CView::SetFov` já força aspecto por chamada (`force_a`): estender para "aspecto da tela dividida" nas duas views | `work/port/ppu_native.cpp` |

Estado que tem de ser por view:

| Estado | A-alt | A-dual |
|---|---|---|
| view/proj, frustum, LOD | grátis (cada quadro só tem uma view) | grátis (por job) |
| sombras / luzes / reflexo | grátis (seguem a cabeça) | chamar `func_002DD6E4`/`E7A08`/`44F7C4` para v2 **entre** os renders, com alvos de sombra reaproveitados: reescrever `func_002D07CC` (0x704 B) nativo |
| G-buffer, luz deferida, SSAO, pós | grátis | mesmos alvos: ou viewport/scissor por metade forçados no backend (inclusive passes de tela cheia, cópias NV3089, luz/SSAO nativos), ou cópia do resultado de v1 antes de v2 |
| exposição automática (readback por quadro) | **mistura as duas cenas** [palpite]: E2 olha | idem |
| HUD (`CDamageMeter.hero` etc., um só) | o mesmo HUD do h1 nas duas metades | idem |
| câmera de cutscene / mira | `CCmAnimated` toma a view padrão; v2 segue no clone | idem |

### B. Truque no backend: reenviar o stream do RSX com outra câmera — **inviável**

- A matriz da câmera não é um constante único: o `ec5f` (SPU) emite **por draw** `MVP = M x VP`, com `M`
  já relativo à câmera (`IN[0xC0]` subtraído), em slots de constante que mudam por material
  (`IN1+0x110`: 0x100, 0x103, 0x10A...) e só quando mudam (`rpi/ec5f-native/RESEARCH.md` §4.2) [código].
  Dá para refazer `MVP' = MVP x VP⁻¹ x VP2` por upload, mas:
- O stream só contém o que o **P1** vê: culling por frustum/BSP e LOD do `bc11` são da view 1 [código];
  a geometria Edge (SPU) descarta triângulos pela viewport/matriz do P1 (`NOTES.md`, resolução) [código].
  O P2 veria buracos, objetos sumindo e LOD errado.
- Luz deferida (bloco `0xA25A80`, matriz de clip em +0x50), SSAO (`0xA26780`, matriz em +0xA0), sombras
  e reflexo são da câmera 1 [código].
- E dobra o custo da thread do RSX (o gargalo em 85..91%) sem dobrar a visibilidade.

Serve no máximo para um P2 colado no P1 olhando para o mesmo lado: não vale o código.

### C. Duas instâncias lado a lado com `coop_net`

- **Tela:** zero código. Duas janelas, cada uma com metade (no niri: duas colunas de 50%; ou `gamescope`
  aninhado). Faltam: escolher o pad SDL por instância (ROADMAP "Controle da porta 0 fixado pelo
  `SDL_JoystickID`" ainda não feito), pasta de save/`user/settings.ini` separada (dois processos gravando
  o mesmo save), áudio duplicado (silenciar uma).
- **Custo:** cada instância ocupa main + RSX + gravação + 5 SPUs (~8 threads a 85..91% na área pesada).
  Duas no 9800X3D (8C/16T) = 16 threads ocupadas, metade em SMT: **[palpite]** ~45..60 fps cada em área
  leve, abaixo de 40 na pesada; RAM e VRAM em dobro.
- **Jogo:** dois mundos simulados separados. `coop_net` só leva posição/velocidade/stick/botões/animação do
  herói (`NET.md`, pacote de 64 B): inimigos, missão, karma, coletáveis divergem; cada um vê o outro como
  marionete. Não é co-op de verdade, é "dois jogos com fantasma".

Bom como demo de uma tarde; não resolve o pedido.

---

## 4. Streaming centrado no h1

- Hoje: `stream_leash` em `coop.c` puxa o clone de volta além de `g_leash = 1500` cm no plano **ou** se
  `dz < -800` (`PS3RECOMP_COOP_LEASH` muda o raio) [código].
- O piso do personagem é só o raio de chão `+75/-50` cm; sem colisão carregada embaixo, o clone cai para
  sempre (`CLONE_LOCOMOTION.md` §3) [código + medido].
- Com tela dividida, o P2 **vai** querer se afastar. O que sai de carga longe do P1: sítios
  `CProxySiteTriggerable` (raio por sítio) e o que usa o foco publicado em `+0x89F0` da view padrão
  [palpite: streaming/LOD/população]. Longe demais: chão some (queda), prédios em LOD baixo ou ausentes,
  sem pedestres/carros na metade do P2.
- Em A-alt, se o `func_002A64E4` vir a view do quadro, o foco **pula** entre P1 e P2 a cada quadro:
  risco de carregar/descarregar em ciclo. Manter o foco no P1 (wrap só no `func_002D07CC`) ou no ponto
  médio quando eles estiverem perto [palpite].
- O limite real do streaming nunca foi medido (`CLONE_TELEPORT.md` L10). E3 mede. Até lá: leash de 15 m
  continua, depois sobe até o raio medido menos uma folga; além dele, puxar o P2 (como hoje) ou empurrar
  o foco para o ponto médio.

---

## 5. Caminho recomendado: A-alt

### 5.1 Ideia

Uma view por quadro. Quadro par: lista de render = {v1}, padrão = v1; quadro ímpar: {v2}, padrão = v2.
Tudo que o motor faz para "a" câmera (culling, LOD, sombras, luzes, reflexo, pós) acompanha a view do
quadro, sem tocar nos sistemas. O backend sabe de qual view é cada flip e põe o quadro na metade certa de
uma imagem persistente, que é o que vai para a janela.

### 5.2 Ganchos

| Lado | Onde | O quê |
|---|---|---|
| PPU | wrap de `func_002D07CC` (`ppu_native` ou `ppu_native_register`, como o `SetFov`) | antes: salvar `[0xA32EC0]`, `[0xA32EC4]`, `[0xA32EB8]` e os elos `+0x2F4/+0x2F8` das views; montar a lista com só `vk` e `[0xA32EB8] = vk` (com o refcount `+4` que o `func_002CFF24` usa); rodar o corpo; restaurar. `func_002CFF24` (chamada no começo do corpo) sai na hora se `[mgr+0xA7EC] != 0`; senão recria a padrão. Como roda todo quadro, **[palpite]** o guarda fica ligado em jogo: ler `u32(0xA3146C)` antes de confiar. Publicar `k` para o backend |
| PPU | `func_002A64E4` | fora do wrap: foco sempre no P1 (seção 4) |
| HLE | `libs/video/cellGcmSys.c`, flip | anexar `k` ao flip que o HLE enfileira (o comentário em 0x100 já reserva o bit 8 "ours" no `bufferId`): o RSX thread lê `k` na mesma ordem da FIFO, sem corrida |
| Backend | `vk_present_window` (`rsx_vulkan_backend.c`) | imagem persistente do tamanho da janela; cada flip faz o blit de `from` para a metade `k` (`vk_window_fit` por metade) e apresenta a imagem inteira |
| Imagem | aspecto | **cima/baixo** reaproveita o ultrawide pronto: cada view a 32:9 (`PS3RECOMP_ASPECT=32:9` + `PS3RECOMP_RT_ASPECT`), HUD espremido no meio (`UW_HUD`, r = 0,5). Lado a lado (8:9) é Vert-/Hor- e o caminho de HUD não cobre "mais estreito que 16:9" |

### 5.3 Riscos de A-alt

| Risco | Decide |
|---|---|
| Estado temporal entre quadros (exposição automática, oclusão/ZPASS, cache de sombra, partículas por câmera) misturando as duas cenas | E2: olhar cintilação; se a exposição oscilar, guardar o estado de exposição por view (achar o bloco) |
| Câmera da view fora da lista não atualiza (`CView::vf24`, interpolação de FOV) | E1: `v2` muda de olho a cada quadro com o clone andando |
| A troca de lista durante o laço quebra algo que guarda o elo `+0x2F4` (lista adiada `0xA32EC8`, elo `+0x2FC`) | E2: só trocar com `[0xA32EC8] == 0` na entrada (medido 0 hoje) |
| Metade a 30 fps com o limite de 60 | limite 120 com split ligado (precisa da medição do relógio `0x9BFC74`, ROADMAP Base 2) |
| HUD do P1 nas duas metades | aceitar no M2; HUD do P2 é outro projeto (`CDamageMeter.hero` por instância, `HERO_LOADER.md` §4) |

---

## 6. Marcos

| # | Marco | Pronto quando |
|---|---|---|
| M0 | Leitura (feita aqui) + E1 | v2 e cam2 existem, seguem o clone, não aparecem na tela |
| M1 | Câmera própria do P2 sem render | o stick esquerdo do P2 anda relativo à cam2 e o direito gira a cam2 (log do olho de v2) |
| M2 | **A-alt** cima/baixo | as duas metades corretas a fps/2, sem cintilação de exposição, 10 min sem trava |
| M3 | Streaming | E3 medido; leash = raio medido menos folga; foco no P1 ou ponto médio |
| M4 | Polimento | limite 120 com split; áudio (ouvinte no P1); P2 fora de cutscene; menu F1 "Tela dividida" |
| M5 (opcional) | A-dual | só se E2 mostrar folga: `func_002D07CC` nativo com sombras por view e corte de alvo por metade |

---

## 7. Primeiro experimento (E1): view 2 + câmera 2, sem render

Objetivo: provar A1..A4 e responder os palpites de spawn, `+0x2CA` e atualização da câmera fora da lista.
Nada na tela muda; o P2 passa a andar relativo à cam2 (aceitável para o teste).

1. Em `coop.c`, atrás de `PS3RECOMP_COOP_VIEW2=1`, no `puppet_tick` depois do `give_clone_skills`:
   A1 (`v2`), ler `vtable(v2)`, `v2+0x2CA`, `v2+0x288`, `[0xA32EC0]` e o contador `0xA33270`; A4 se `v2`
   entrou na lista; A2; A3 (`cam2`, ler `vtable(cam2)`, `cam2+0x108`, `cam2+0x11C`).
2. Uma linha `[coop] view2` por segundo: `v2+0xA0` (olho), `cam2+0x114` (volume), posição do clone,
   `pad1+0x67C`, `[0xA32EC0]`.
3. Por fora, só leitura, o script de `/proc/<pid>/mem` (abaixo) em laço de 1 s.

Esperado: `v2` com vtable 0x8F0FD0 e endereço != `0x49291680`; `pad1+0x67C == v2`; `cam2` com
vtable 0x8D7F18, `+0x11C == clone`, `+0x108 == v2`; lista de render ainda com 1 entrada; olho de `v2`
acompanhando o clone a ~400 cm (como o da view 1 em relação ao h1: medido 395 cm).
Se o olho de `v2` não se mexer: a câmera só é tickada para a view da lista; E2 então passa a pôr `v2` na
lista nos quadros ímpares (que é o A-alt de qualquer jeito).

**E2** (custo e correção): com `v2` também na lista (`=2`), a tela mostra a última view renderizada
(sobrescreve a 1) e o `[rsx fps]` mede o custo real de duas views no quadro (decide M5); depois o wrap
de A-alt sem backend (tela pisca entre P1 e P2 a cada quadro) para olhar cintilação de exposição.

**E3** (streaming): `PS3RECOMP_COOP_LEASH=100000`, P2 andando em linha reta para longe do P1; logar a
distância no primeiro quadro com `clone+0x390 == 0` por mais de 1,5 s e o `CProxySite` mais próximo.

Leitura ao vivo (só leitura; o `vm_base` se acha casando os bytes do EBOOT em 0x10230, como em
`CLONE_LOCOMOTION.md` §7; `rb/u8/u32/s32/f32/v4` iguais aos de lá):

```python
print('hero', hex(u32(0xA011A4)), 'default', hex(u32(0xA32EB8)))
for p in (0, 1):
    pad = 0xA058D0 + p * 0x690
    print('pad', p, 'views', hex(u32(pad + 0x67C)), hex(u32(pad + 0x680)))
v = u32(0xA32EC0)
while v:
    cam = u32(v + 0x318)
    print(hex(v), 'vt', hex(u32(v)), '2CA', u8(v + 0x2CA), '288', hex(u32(v + 0x288)), 'joyid', s32(v + 0x30C),
          'eye', v4(v + 0xA0), 'cam', hex(cam), cam and hex(u32(cam + 0x11C)), 'tan', f32(v + 0x2A8), f32(v + 0x2AC))
    v = u32(v + 0x2F4)
print('render array', s32(0xA33270), '/', s32(0xA33278), 'deferred', hex(u32(0xA32EC8)), 'focus', v4(u32(0xA32EB8) + 0x89F0))
```

---

## 8. Confiança

| Afirmação | Status |
|---|---|
| Lista de views por pad em `pad+0x67C`, `set_joyid` move a view entre pads | código |
| View padrão `[0xA32EB8]` criada só por `func_002CFF24`, com `joyid 0` | código; valor medido |
| Pad 1 sem view; lista de render com 1 view, array cap. 8 | medido |
| Stick do herói e stick de câmera (`CCmInterpolated`) pela view do pad | código |
| `CCmStandard+0x11C` = sujeito (h1), `+0x108` = view, `+0x114` = volume | medido; escritores: código |
| `CPo::vf75` cria câmera com sujeito = objeto | código no fluxo; classe criada: palpite |
| `func_002D07CC` percorre a lista de views (visibilidade e render por view) | código |
| Sombras, luzes, reflexo só para a cabeça da lista | código |
| Walker de cena e LOD por view | código (`bc11`) |
| `MVP` pré-multiplicado por draw no SPU (`ec5f`): B inviável | código |
| `[view+0x89F0]` é foco de streaming | palpite (valor = olho, medido) |
| Câmera fora da lista de render continua atualizando | palpite (E1) |
| Spawn de `func_002CFF24` repetido cria view nova | palpite (E1) |
| Custo de A-dual x1,6..1,9 | palpite (E2) |
| Raio de streaming | não medido (E3) |

## Apêndice. Endereços

| Endereço | O que é |
|---|---|
| 0xA058D0 (+0x690 por pad), `pad+0x67C/+0x680` | pads; lista de views (elo `view+0x310/+0x314`) |
| 0x43E250 / 0x189EB0 / 0x189DF8 / 0x1895E4 / 0x189C64 | `CView::set_joyid` / tira do pad / põe no pad / primeira view do pad / view por joyid (-1 = padrão) |
| 0xA26C80 | gerente de render; `+0xC238` = 0xA32EB8 view padrão, `+0xC240` = 0xA32EC0 lista de render (elo `+0x2F4/+0x2F8`), `+0xC248` = 0xA32EC8 lista adiada (elo `+0x2FC/+0x300`), `+0xC300` contexto de passe |
| 0xA3326C / 0xA33270 / 0xA33278 | array de `view+0x60` / contagem / capacidade (`CView::vf17`/`vf18`) |
| 0x35EB98 / 0x35EA8C | põe / tira view da lista de render (também registra em 0xABDB00) |
| 0x2CFF24 | cria a view padrão (spawn `+0x10 = 477`, `func_001B2494`) |
| 0x2D07CC | driver de render do quadro (chamado em 0x1DB7BC por `func_001DB544`) |
| 0x443404 -> 0x442B04 -> 0x442610 | consulta de visibilidade da view (`view+0x800`) |
| 0x2D7204 / 0x2D5C34 / 0x2D4DCC | render de uma view / montagem / envio |
| 0x2DD6E4 (0xA20CD0) / 0xE7A08 (0x9D6010) / 0x44F7C4 (0xABDB00) | sombras / luzes com sombra / reflexo, para a cabeça |
| 0x2A64E4 | publica `[0xA32EB8]+0x89F0` por quadro (0x1DB7A4) |
| 0x28FB0C / 0x76D14 / 0x86B20 / 0x43E318 | `CPo::vf75` cria câmera / grava sujeito `+0x11C` / liga câmera à view / pilha de câmeras da view |
| 0x86F28 | troca de modo de câmera para a view de um `joyid` |
| 0x8D888 (0x8DA8C) | `CCmInterpolated::vf44`: pad = view da câmera |
| 0x7E7F0 / 0x77CB0 | `CCmStandard::vf44` / compara sujeito com o herói global |
