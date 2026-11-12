# Clone sem animação nem efeitos: o que o herói 1 tem e o clone não

Leitura estática do `EBOOT.elf` (`work/tools/re/who.py -d`, `work/runs/re/{symbols,index}.json`) e
**uma leitura só de leitura** da memória do jogo (`/proc/506628/mem`, run `/tmp/play_run4.log`,
h1 = `0x493D5EA0`, clone = `0x49E24050`). Nada foi escrito, nada foi morto; `coop.c` e o build
não foram tocados. Scripts de leitura em `/tmp/canim/` (`gm.py`, `chain.py`, `kids2.py`,
`cont.py`).

Atenção sobre a amostra: durante as leituras o mundo estava **pausado** (o log mostra
`hero1 vf83 0 mgr 0` e o tempo dos clipes não andou entre amostras). Os campos estáticos valem;
nada sobre "o que avança por quadro" saiu dessa amostra. Depois o processo foi fechado pelo
usuário (o log termina em `[rsx] window closed`), então não houve segunda rodada.

Legenda: **[código]** = li a instrução; **[vivo]** = li na memória do jogo; **[palpite]** = hipótese.

---

## 0. Resumo

1. **O clone não tem nenhum objeto filho.** O h1 tem **518** filhos `CLo` (lista em `obj+0x110`,
   elos `+0x20/+0x24`): 159 `CParticleSystem`, 8 `CLightningWrap`, 10 `CSo` (rigs de efeito com
   partículas/raios/`CSwoosh`/`CAttackDamage`/`CLight` dentro), 31 `CLight`, 5 `CFlare`, 17 `CFill`,
   câmeras (`CCmSnipe`, `CCmInterpolated`, `CCameraDriver`, 16 `CCameraVolume`), HUD
   (`CDamageMeter`, `CMeleeComboMeter`, `CControlPrompt`, `CBriefingBox`), `CPlagueManager`,
   `CRadio`... O clone tem `obj+0x110 = 0`. **[vivo]**
2. **Esses 513 filhos vêm do arquivo de proxy do herói, não do `CHero`.** O container do site do
   h1 (`C = [[h1+0x18]+0x1C] = 0x49388550`) tem 679 objetos, entrada 0 = h1 (`h1+0x5C = 0`), e
   513 deles são filhos diretos do h1. Os 5 filhos do h1 fora do container são os 4 `CAnimation` e
   o `CAnimBlendStrafe` criados pelas skills. **[vivo]** `func_002A2B78` cria **todas** as
   entradas de placement do arquivo (pai = `C.objs[s16(e+6)]`); `func_001B2494` cria só o
   registro do herói. **[código, CLONE_SPAWN_INIT §1.1/1.2]**
3. **A configuração de animação e de poderes da `CHeroGunSkill` é de script e está vazia no
   clone.** Tabela de poderes `skill+0x91C+4*p`: **45 handlers no h1, 0 no clone**. Também vazios no
   clone: `ASSIST_ANIMATION` (`+0x130`, h1 = `0x69377`), `ADDITIVE_WATER_DAMAGE_ANIM` (`+0xB04`, h1 =
   `0x8D62`), `STRAFE_CAMERA` (`+0x718`, h1 aponta para um filho `CCmSnipe` dele), `+0xCF8` (h1 aponta
   para um filho `CProxySite` dele), `+0xC14` (`CUno`). **[vivo]** Quem preenche a tabela é o método
   de script `SET_POWER_HANDLER` (0x4DC9EC -> `func_001691F8`, `stw handler, 0xC(skill+0x910+4p)`).
   **[código]**
4. **Efeito de poder = evento de script mandado ao objeto do handler.** Os slots do handler
   (vtable 0x8DE010: vf5 0x1566E0, vf6 0x155A20, vf8 0x155944) chamam `func_00049544([handler+0x28],
   evento, ...)`, o mesmo "manda evento ao script do objeto" de `func_001B0B10`. Sem handler, nenhum
   evento, nenhum efeito. **[código]** Que `handler+0x28/+0x30` apontam para filhos de efeito do
   próprio herói é **[palpite]** (não deu tempo de ler os handlers vivos).
5. **Animação do CStep também é de script.** `h1+0x1420` = `CAnimation` do piscar
   (`CStep::set_EYES_CLOSED_ANIMATION` 0x3471D0 -> `func_0034705C`), `h1+0x1454` = outra
   `CAnimation` (18 clipes, prioridade 10). Clone: `0` e lixo. **[vivo + código]**
6. **O caminho que cria `CAnimation` não olha "o herói".** `func_0030BF40 -> func_0030B454 ->
   func_00028D98 -> func_0002048C -> func_001B2494` só lê `dono+0x5A`, o dicionário do registro e
   o classinfo; nenhum deles está entre os 126 leitores de `[0xA011A4]`. Também fora da lista:
   `CSkillManager::vf5` (tick), `CAnimSkill::vf5`, `CHeroGunSkill::vf5/vf8`, ctor do
   `CHeroPowersManager` (0x33C208), `CJumpSkill`. **[código: varredura de `data_refs` de 0xA011A0/A4]**
   Ressalva: a varredura só pega acesso por slot de TOC conhecido.
7. **No instante lido o clone estava caindo por baixo do mapa**: `z = -9320.6` (h1 em `14.0`), chão
   `+0x390 = 0`, folha da cadeia = `CJumpSkill` com `JUMP_STATE (+0x118) = 2`, `FALL_STATE (+0x120)
   = 4`, `AIM_ANIMATION (+0x3FC) = -1`, `+0x34 = 0`, e **nenhum** `CAnimation`. **[vivo]**
   `stream_leash` do `coop.c` só mede `dx,dy`, então um clone que atravessou o chão fica embaixo
   indefinidamente se estiver a menos de 15 m no plano. **[coop.c]**

Conclusão: o que falta não é um sistema "só do herói" ligado pelo global. É **o pacote que o spawn
do site dá ao herói**: os 678 objetos do arquivo de proxy (efeitos) e o script de configuração que
liga skills, animações e handlers de poder a eles. O global só aparece de novo quando o clone for
**usar** poderes e parkour (seção 4).

---

## 1. Comparação viva h1 x clone **[vivo]**

### 1.1 Cadeia de skills

```
h1    mgr 0x493A6940  [0] CHeroGunSkill 0x4949F5F0 arg 180 -> [1] CBalancedIdleSkill 0x494A1F70 arg 181
                         ANIM 0x494A2010 clipe 16/30, prio 0, t=2.985
clone mgr 0x49D7F6C0  [0] CHeroGunSkill 0x49D2CC30 arg 180 -> [1] CJumpSkill 0x49E20000 arg 218
                         (sem CAnimation)
```

`mgr+0x28/+0x2C` do clone ficou em `383/0xB4` (o `give_clone_skills` grava o pendente à mão antes do
`func_002F6C38` e ninguém limpa). Inofensivo com raiz presente; se um `RESET_SKILLS` tirar a raiz,
`func_002F6C3C` reaplica. **[vivo + coop.c]**

### 1.2 As 4 `CAnimation` do h1 e quem as segura

| `CAnimation` | Dono do ponteiro | Clipes / prio / alpha | Origem |
|---|---|---|---|
| `0x494A2010` | `CBalancedIdleSkill+0x3C` (e `+0xE4`) | 30 / 0 / 1.0 | trait da skill filha (arg 181) |
| `0x49485C70` | `CBalancedIdleSkill+0xC4` | 1 / 9 / 1.0 | camada aditiva da mesma skill **[palpite]** |
| `0x493760F0` | `h1+0x1420` | 1 / 15 / 0.0 | piscar (`EYES_CLOSED_ANIMATION`, script) |
| `0x4948D640` | `h1+0x1454` | 18 / 10 / 1.0 | não identifiquei o setter **[lacuna]** |

### 1.3 Campos do objeto

| Campo | h1 | clone | Nota |
|---|---|---|---|
| `+0x110` (1º filho) | `0x493E6430` | `0` | 518 x 0 filhos |
| `+0x10` instância de script | `0x400B64D0` | `0x400C97B8` | os dois têm instância (palavras internas diferentes) |
| `+0x1EF8..+0x1F0B` (`IS_*_ENABLED`) | iguais | iguais | descarta D8 do CLONE_SKILLS |
| `+0x375` FROZEN / `+0x377` / `+0xA8` | 0 / 0 / 1 | 0 / 0 / 1 | |
| ativação `+0x43C` estado / `+0x444` | 4 / 0 | 5 / 1 | ver 1.4 |
| `+0x390` chão | `0x43C1E070` | `0` | clone no ar |
| `+0x90` z | 14.0 | -9320.6 | clone embaixo do mapa |
| `+0x11E` slot de pose | 0 | 1 | |

### 1.4 Correção de nome no CLONE_SPAWN_INIT §2.4

`sub+0xC4` (`obj+0x444`) é o contador **`NEVER_FREEZE`**, não "forçar inativo":
`func_00140CD0` (+1, vai a estado 5) é chamado por `CStep::PUSH_NEVER_FREEZE` 0x4DB240 e
`CJumpSkill::vf5`; `func_00140C04` (-1) por `CStep::POP_NEVER_FREEZE` e `CJumpSkill::vf6`. Estado 5 =
"não congela". O `5/1` do clone é só a `CJumpSkill` ativa. **[código]**

---

## 2. De onde vem o pacote do herói **[código]**

```
CHeroSite (vtable 0x8DE0F8)
  func_00158998(r3 = out, r4 = site)                variante = [[site+0x14]+0x98][site+0xA8].+4
    func_002A2B78(out, site, variante, 0, -1)
      container C (0x40 B), arquivo F = [C+0xC]
      para cada entrada de placement i (0x44 B):  func_002A06C8 -> func_001B23A8(registro, grupo, pai, ctx, 0)
          pai = C.objs[s16(e+6)] se >= 0          <- é assim que 513 objetos viram filhos do h1
      func_0029FE10(C): vf6 + func_001B0610 por objeto
        -> func_0029F7F4(C): func_001B0BCC(obj) + vcall 9, por objeto; depois os links func_002A1FC0
  [out] recebe uma referência ao container (contagem em C+0). func_0036680C, o job que chama o
  spawn do herói, só decrementa; se zerar: func_0029F950(C) + func_0048B87C(C).
```

O `SET_ROOT_SKILL` do h1 sai de `lr = 0xFC0A8` (dentro do `func_000FB9C8`, o interpretador de
bytecode) logo depois do ctor, na mesma rajada do spawn do site. **[vivo: log linhas 2096-2101]**
Os métodos de configuração da gun skill (`SET_POWER_HANDLER`, `ADD_POWER_CLIP_SET` 0x4DCADC,
`ADD_STANCE` 0x4E74C4, `ADD_ATTACK` 0x4DCC80, `POWERS_ANIMATION` set 0x6ABA20) só têm chamador de
script. **[código]** Qual script (init do registro `1B0BCC`, link `2A1FC0`, ou handler de evento da
instância `+0x10`) chama esses métodos para o h1 **não está provado** (diagnóstico R0).

---

## 3. Receita, em ordem

Tudo no ponto limpo do `puppet_tick`, thread do jogo, `*c` salvo e restaurado a cada chamada
(padrão `make_clone`). Cada função liftada nova precisa de um `coop_call_*` em `main.cpp`. Os
observadores novos precisam do endereço em `PROBES` (`tools/ppu_native_entries.py`) e de um
relift, igual ao 0x162D38.

### R0. Diagnóstico de quem configura o h1 (sem efeito, faça primeiro)

Observadores que devolvem 0, filtrando `owner == g_hero` (`owner = [r3+0x1C]` para métodos de
skill, `r3` para métodos de `CStep`), com `backtrace()` igual ao `on_hero_create`:

| Endereço | O quê |
|---|---|
| 0x4DC9EC | `CHeroGunSkill::SET_POWER_HANDLER` (r4 = vetor de args: `[0]` powerk, `[2]`/`[3]` refs) |
| 0x4DCADC / 0x4E74C4 / 0x4DCC80 / 0x6ABA20 | `ADD_POWER_CLIP_SET` / `ADD_STANCE` / `ADD_ATTACK` / `set_POWERS_ANIMATION` |
| 0x3471D0 | `CStep::set_EYES_CLOSED_ANIMATION` |
| 0x1B0BCC, 0x2A1FC0, 0x29F7F4, 0x158998 | init de script, link, pós-init do container, spawn do site |

Decide o ramo: se os `SET_POWER_HANDLER` do h1 saem de dentro do `29F7F4` (init ou link), **R2**
entrega tudo de graça. Se saem de outro lugar (carregar o save, desbloquear poder), R2 entrega os
efeitos e é preciso reproduzir essa outra chamada. Para cada ref de `SET_POWER_HANDLER`, logar a
vtable e `[ref+0x1C]` (pai): mostra se o handler aponta para filhos do h1 (fecha o palpite do §0.4).

### R1. Tirar o clone de baixo do mapa (barato, independente)

- `stream_leash`: medir também `dz` (ex.: `|clone.z - hero.z| > 500` puxa de volta). **[coop.c]**
- Depois de cada `set_pos` do clone: `CSo::SNAP_TO_GROUND` 0x4DC1C4, `r3 = clone`
  (CLONE_RUN C13). **[código no endereço; palpite no efeito]**
- Conferir em seguida `clone+0x390 != 0` e a folha deixar de ser `CJumpSkill`.
Risco baixo. Sozinho não traz efeitos nem a config de poderes.

### R2. Segundo herói pelo spawn do site (recomendado)

Substitui o `make_clone`. Dá ao H2 o mesmo pacote do h1: 678 objetos do arquivo, init de script,
`vf9`, links, raiz `383/0xB4` agendada pelo próprio script.

| # | Chamada | Registradores / campos | Por quê |
|---|---|---|---|
| 1 | achar o site | `C1 = [[h1+0x18]+0x1C]`, `site = [C1+0x34]`; exigir `[site] == 0x8DE0F8` | o site é o dono do container (`func_0029F614` grava `C+0x34`) |
| 2 | ligar guardas | `t_in_spawn = 1` (senão `on_hero_ctor` dispara `coop_world_reset`); G1 em `CPo::vf79` 0x290054: devolver 1 (pula) se `r4 == 0` e `r3 != h1`, enquanto `t_in_spawn` | o script do herói pode pedir o pad 0 |
| 3 | `func_00158998` | `r3 = out` (palavra de guest livre zerada, ex. `0x5A001000`), `r4 = site` | spawn completo, flag 2 (põe o H2 na transformação do site) |
| 4 | ler o resultado | `C2 = [out]`, `H2 = [[C2+0x24]+0]`; exigir `[H2] == 0x8DD9F8`, `H2 != h1`, `[C2+0x28] == [C1+0x28]` (679) | |
| 5 | devolver o global | `func_004A38E0(r3 = H2+8, r4 = 0xA011A4)`; `[0xA011A4] = h1`; `func_004A3770(r3 = h1+8, r4 = 0xA011A4)` | igual ao `make_clone` |
| 6 | guardar a referência | **não** decrementar `[C2+0]`; guardar `C2` para o teardown | sem ela, zerar o contador destrói o container |
| 7 | tirar os singletons | para cada `o = [[C2+0x24]+4*i]` cuja vtable seja de `CCameraDriver`, `CCmInterpolated`, `CCmAnimated`, `CDamageMeter`, `CMeleeComboMeter`, `CControlPrompt`, `CBriefingBox`, `CRadio`, `CPlagueManager`, `CTextBox`, `CTextListWidget`, `CDebugMenuCommand`: `func_001B1AC8(r3 = o)` (UNSPAWN), com `[0xA011A4] == h1` | HUD e câmera duplicados. A lista é **[palpite]**; tirar o mínimo e olhar a tela |
| 8 | posição e descongelar | `set_pos(H2)`, `func_00140C28(r3 = H2+0x380)`, se `FROZEN`: `func_00342A78(r3 = H2)` | igual ao `give_clone_skills`, **sem** o `func_002F6C38` |
| 9 | pad | sombra (`H2+0x2B4`) ou `claim_pad1` como hoje | depois do 3, porque o script pode mexer |
| 10 | manter | o hook `on_power_sync` (0x162D38) para a gun skill do H2 | a briga de autosave do CLONE_AUTOSAVE continua possível |

Leituras de aceite: filhos de `H2+0x110` perto de 513; tabela `[[H2+0x378]+0x34]+0x91C` com 45
handlers; `H2+0x1420 != 0`; `[0xA011A4] == h1`; `[0xA058D0+0x600] == h1+0x2B0` (pad 0 ainda do h1).

Riscos:
- **Memória/orçamento**: 679 objetos a mais (159 sistemas de partícula). Heap 0 é o heap do nível.
  **[palpite]** que cabe; medir.
- **Script duplicado**: 22 `CStimulus`, `CGunTarget`, `CLoList`, 4 `CWorld` vêm junto. Não sei o que
  fazem em dobro. **[lacuna]**
- **Recarregar skin** (`SET_CURRENT_SKIN_AND_RELOAD` 0x4DA160) e `UNSPAWN_ALL` do site agora
  enxergam o segundo container (está na lista `site+0xA0/+0xA4`): o H2 some junto. Tratar como
  "mundo novo" no `coop.c`.
- Se o H2 for destruído com o global nele, o tratador 0x14C81C zera o global (HERO_LOADER §5).

### R3. Plano B, mantendo o clone do `func_001B2494`

Os passos 6, 7 e 9 do CLONE_SPAWN_INIT §4 (`func_001B0BCC`, vcall 9, link do h1) dão ao clone a
configuração de script que não depende de filhos (piscar, talvez handlers). **[palpite forte de
problema]**: refs que o script resolve por índice de container apontam para os filhos **do h1**,
então os efeitos podem sair no corpo do h1. Só usar se R2 for inviável, e com o log do R0 dizendo
que os handlers não apontam para filhos.

---

## 4. Leitores do global que pegam o clone depois que ele tiver poderes **[código]**

Varredura de `data_refs` para 0xA011A4 (126 funções). Os que importam para animação/efeito/controle:

| Função | O que faz com o global | Efeito no clone |
|---|---|---|
| `func_000F0020` (de `CBullet::vf79`) | `GET_SKILL([hero+0x378], 383)` e `func_001624E4` (slot de poder) | raio/projétil do clone consulta a tabela de poderes **do h1** |
| `CPoleSkill::vf2` 0x221274 (0x2213AC, 0x221678) | lê `[hero]+0x2B4` (pad) | poste do clone obedece o pad do h1 |
| `func_00225168` (`CBarSkill`) | lê `[hero]+0x2B4` | barra do clone obedece o pad do h1 |
| `CEdgeSkill::vf5` 0x214408 | compara `r4` com o global | borda: caminho diferente para o clone |
| `func_000EDB98` (`vt_008DBEB8::vf2`, área de `CElectrocutedSkill`) | usa o global | dreno/eletrocução só do h1 **[palpite no papel]** |
| `func_0014B654` (de `func_000C73CC`) | lê `[hero]+0x2BB3` | flag de FX de dreno do h1 |
| `CDamageRec::get_IS_DAMAGE_FROM_HERO` 0xC8590 | compara a origem com o global | dano do clone não é "do herói" |
| `func_002DA410` (`CViewShadowMap`) | compara com o global | sombra de alta qualidade só no h1 **[palpite]** |

Técnica de correção (para depois de R2): hook nativo na entrada da função que, quando o sujeito é
do H2 (`skill+0x1C == H2`, ou dono da bala), grava `[0xA011A4] = H2`, chama o corpo liftado por um
`coop_call_*` e devolve o global para h1 antes de retornar 1. Só funciona se o `coop_call_*` não
passar de novo pelo despacho nativo **[palpite; conferir em `ppu_native.cpp` 695..730]**. Não usar
as listas fracas (`func_004A3770/38E0`) nessa troca curta.

`PLAYABLE` (0xA112B0): sem consumidor (CLONE_PROBLEMS §5.2). Nada de animação depende dele.

---

## 5. Tabela de confiança

| Afirmação | Marca |
|---|---|
| clone com 0 filhos, h1 com 518 (513 do container de 679, entrada 0 = h1) | vivo |
| `func_002A2B78` cria todas as entradas do arquivo; `func_001B2494` só o registro | código |
| tabela `+0x91C` 45 x 0; `+0x130`, `+0xB04`, `+0x718`, `+0xCF8`, `+0xC14` vazios no clone | vivo |
| `SET_POWER_HANDLER` grava `skill+0x91C+4p` | código |
| handlers disparam `func_00049544` no objeto `+0x28` | código |
| handlers apontam para filhos de efeito do herói | palpite (R0) |
| `h1+0x1420` = piscar, via script | vivo + código |
| criação de `CAnimation`, tick do manager, `CHeroGunSkill::vf5/vf8`, `CJumpSkill` não leem o global | código (limite da varredura) |
| clone caindo em `z = -9320`, sem chão, em `CJumpSkill` sem animação | vivo (mundo pausado) |
| `+0x444` = `NEVER_FREEZE` | código |
| R2 dá ao H2 a config de script e os efeitos | palpite forte (mesmo caminho do h1) |
| lista de singletons do passo R2.7 | palpite |
| leitores da seção 4 | código nos acessos; efeito: palpite onde marcado |

## 6. Lacunas

1. Quem chama `SET_POWER_HANDLER` e cia. para o h1 (R0).
2. Setter de `h1+0x1454`.
3. Por que o clone atravessou o chão (consulta de chão, zona de colisão carregada, ou o `set_pos`
   antes da ativação). CLONE_TELEPORT L10 e CLONE_RUN C13 medem.
4. O que `CWorld`/`CStimulus`/`CLoList` do arquivo do herói fazem em dobro.
5. Leitores do global que carregam a base por registro e não aparecem em `data_refs`.
