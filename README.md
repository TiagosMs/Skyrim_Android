# The Elder Scrolls V: Skyrim (2011) para Android — Fork Otimizado

<div align="center">

[![Versão](https://img.shields.io/badge/Vers%C3%A3o-0.30-c9a45c?style=for-the-badge)](https://github.com/TiagosMs/Skyrim_Android)
[![Plataforma](https://img.shields.io/badge/Android%209%2B-ARM64-2e7d32?style=for-the-badge)]()
[![Gráficos](https://img.shields.io/badge/Vulkan-Qualcomm%20SGSR%20v1-1565c0?style=for-the-badge)]()
[![Extras](https://img.shields.io/badge/Lock--On%20%7C%20Menu%20In--Game%20%7C%20Mods-6a1b9a?style=for-the-badge)]()

**Jogue *Skyrim* (2011 / Legendary Edition) rodando nativamente em celulares e consoles portáteis Android — sem precisar de emulador de Windows.**

[Destaques](#-o-que-este-fork-traz) · [Controles](#-controles-e-atalhos-no-jogo) · [Câmera 3ª Pessoa](#-câmera-em-3ª-pessoa-moderna) · [Mods](#-mods-o-que-funciona) · [Como Usar](#-como-instalar-e-jogar) · [FAQ](#-perguntas-frequentes-faq) · [Docs Técnicas](#-documentação-e-compilação)

</div>

---

## Créditos ao Criador Original

Este projeto é um **fork pessoal** baseado no trabalho incrível de **[@ttom795](https://github.com/ttom795)** em **[ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android)**.

Todo o mérito pela arquitetura original — que transforma o executável de PC do Skyrim em código nativo ARM64 para rodar direto no Android — pertence ao criador original.

- Repositório original: [github.com/ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android)
- Discord da comunidade original: [discord.gg/df3cK2JCqs](http://discord.gg/df3cK2JCqs)
- Histórico original de versões: [RELEASES.md](RELEASES.md)

> **Aviso importante:** Este repositório contém **apenas o código-fonte do port** — nenhum arquivo ou executável do jogo está incluído. Você precisa usar a sua própria cópia de PC de *The Elder Scrolls V: Skyrim* (2011 / Legendary Edition, 32-bit).

---

## O que este Fork traz (`v0.30`)

Este fork foi pensado para transformar a experiência em portáteis e celulares Android (com foco especial em **Snapdragon 865 / Adreno 650**, como o *MANGMI Pocket Max*, *Retroid Pocket 5/Flip 2*, *Odin*, etc.) em algo próximo de um jogo de console:

- **Desempenho suave e estável:** roda **30 FPS cravados em 720p** com folga (e até **45–55+ FPS** no modo *60 FPS Turbo*), sem travadinhas de carregamento de gráficos e com menos consumo de bateria/calor.
- **Imagem muito mais nítida (Qualcomm SGSR v1):** amplia resoluções menores (como 540p ou 720p) para 1080p com nitidez muito superior ao esticamento comum, praticamente sem perder FPS.
- **Lock-On estilo *Dark Souls* nativo (`v0.30`):** trave a mira em inimigos com 1 clique no analógico direito (`R3`), troque de alvo com o stick direito e veja o marcador dourado em 3D sobre o inimigo — **sem precisar de SKSE**.
- **Câmera em 3ª Pessoa Moderna (`v0.30`):** escolha direto no app entre **Ação Moderna (Witcher)**, **God of War (Ombro Próximo)**, **Souls / Elden Ring** ou **Vanilla**.
- **Menu Rápido dentro do jogo (`v0.29`):** mude limite de FPS, nitidez SGSR, contador de FPS, mudo de áudio, controles e Lock-On **sem sair da partida**, e clique em **Salvar e Sair p/ Launcher** para fazer Quicksave automático e voltar ao menu inicial limpo.
- **Launcher estilo console (5 abas):**
  - **Jogar:** mostra seu último save com miniatura e inicia o jogo em 1 toque.
  - **Gráficos:** perfis prontos de 1 clique (*Bateria 30*, *Equilibrado 30*, *Qualidade 30 SGSR*, *60 FPS Turbo*), seletor de câmera, FOV, grama e drivers Vulkan customizados (**Adreno / Turnip**).
  - **Mods:** instale, ligue/desligue e reordene mods isoladamente — com suporte completo a **tradução PT-BR** (inclusive no Menu Principal) e **mods de dublagem** (vozes xWMA funcionando sem estalos).
  - **Controles:** suporte completo a controles físicos + testador visual em tempo real + controles touch opcionais.
  - **Saves & Sistema:** backup/restauração de saves em `.zip` e diagnóstico do aparelho.
- **Aceita cópias DRM-Free / Pessoais:** funciona com qualquer cópia 32-bit desempacotada de *Skyrim* (2011 / Legendary Edition), além da versão Steam desempacotada.

---

## Controles e Atalhos no Jogo

| Comando | Ação |
|---|---|
| **`Select + Start`** *(ou botão **Voltar** / pílula **`MENU`**)* | Abre ou fecha o **Menu Rápido In-Game** |
| **`R3`** *(clique no analógico direito)* | **Travar / Destravar Lock-On** no inimigo *(se não houver alvo na frente, alterna 1ª/3ª pessoa normalmente)* |
| **Analógico Direito** *(toque para esquerda/direita)* | Troca para o próximo inimigo enquanto o Lock-On estiver ativo |
| **`Select + LB`** | Salvar rápido (**Quicksave — F5**) |
| **`Select + RB`** | Carregar rápido (**Quickload — F9**) |
| **`Select + Y`** | Alterna o contador de FPS na tela (`Desligado` → `FPS` → `FPS + ms`) |
| **`Select + X`** | Abre o Console de comandos (`~`) + teclado na tela |

---

## Câmera em 3ª Pessoa Moderna

Você pode trocar o estilo de câmera direto em **Gráficos → Câmera 3ª Pessoa** (ou pelo **Menu In-Game**), com **zero impacto no FPS**:

| 0. Vanilla (Original 2011) | 1. Ação Moderna / Witcher *(Padrão)* |
| :---: | :---: |
| ![Vanilla](images/camera/0_vanilla.jpg) | ![Ação Moderna](images/camera/1_acao_moderna.jpg) |
| **2. God of War (Ombro Próximo)** | **3. Souls / Elden Ring (Afastada)** |
| ![God of War](images/camera/2_god_of_war.jpg) | ![Souls](images/camera/3_souls_elden_ring.jpg) |

> Veja detalhes e comparações completas em **[docs/CAMERA_3A_PESSOA.md](docs/CAMERA_3A_PESSOA.md)**.

---

## Mods: O que Funciona?

Como o port roda o jogo nativamente em ARM64 (sem emular Windows nem injetar DLLs de PC):

- **FUNCIONAM 100%:** mods comuns (`.esp`, `.esm`, `.bsa`), traduções PT-BR, dublagens de voz, texturas, melhorias de rosto/cabelo, mods de combate/perks sem SKSE, e substituidores de animações (`.hkx`).
- **NÃO FUNCIONAM:** **SKSE** (`skse_loader.exe`, `skse_1_9_32.dll`) e mods que dependam de plugins `.dll` x86 (como *SkyUI MCM*, *DAR/OAR*, *TK Dodge* ou *Simple Lock-On* — mas o port já inclui **Lock-On nativo** integrado!).
- **Importante:** baixe sempre mods da seção **Skyrim (Classic / Legendary Edition)** no Nexus Mods — mods de *Special Edition (SE)* ou *Anniversary Edition (AE)* não são compatíveis.

### Combinação recomendada para combate e 3ª pessoa (100% compatível sem SKSE)
- **Wildcat - Combat of Skyrim** *(combate mais tático e rápido; configure pelo poder "Wildcat - Configuration" no menu de magias)*
- **Mortal Enemies** *(remove a rotação automática dos inimigos durante golpes, permitindo desviar andando)*
- **Ordinator - Perks of Skyrim** *(reforma completa das árvores de habilidades)*
- **360 Walk and Run Plus** *(movimentação em 360° com a arma guardada)*
- **Proper Aiming** *(alinha flechas e magias exatamente na mira em 3ª pessoa)*
- **D13 Faster Get Up Stand Up** e **No Spinning Death Animation**

---

## Como Instalar e Jogar

### O que você precisa
- **Celular ou portátil Android 9+ (64-bit / ARM64)** com suporte a Vulkan 1.1, **3 GB+ de RAM** e **~7 GB livres**.
- Sua cópia de PC de **The Elder Scrolls V: Skyrim (2011 / Legendary Edition — 32-bit DirectX 9)**.
  - *Incompatível:* **Special Edition (SE)** e **Anniversary Edition (AE)** (`SkyrimSE.exe`) são 64-bit DirectX 11 e não funcionam neste port.

### Arquivos da sua pasta de PC que devem ir para o Android
Copie para uma pasta no armazenamento interno do Android (por exemplo, `Armazenamento Interno/Skyrim/` — evite `Android/data`):
- `TESV.exe` *(desempacotado / DRM-free; se for da Steam, use o Steamless antes)*
- `d3dx9_42.dll` *(versão 32-bit)*
- `binkw32.dll`
- `X3DAudio1_7.dll` *(versão 32-bit)*
- Pasta `Data/` *(DLCs Dawnguard, HearthFires e Dragonborn funcionam normalmente; recomendamos **desativar** `HighResTexturePack01-03.esp` para economizar ~4,7 GB e memória)*

### Primeiros passos no App
1. Instale o APK compilado no seu Android.
2. Abra o **Skyrim Fork**, toque em **Selecionar pasta do jogo**, aponte para a pasta onde você colocou os arquivos e conceda permissão de armazenamento.
3. Na aba **Gráficos**, escolha o perfil ideal para seu aparelho:
   - **Recomendado para Snapdragon 865 / Adreno 650:** use o **driver Vulkan do sistema (Adreno)** (é ~47% mais rápido que Turnip neste port), perfil **Equilibrado 30** (720p) ou **Qualidade 30 SGSR**.
4. Clique em **Jogar**!

*Seus saves, mods (`port/mods`) e configurações ficam guardados dentro da pasta `<sua-pasta-do-skyrim>/port/`, então você nunca perde nada ao atualizar ou reinstalar o app.*

---

## Perguntas Frequentes (FAQ)

<details>
<summary><b>Por que não há um APK pronto para baixar direto aqui no GitHub?</b></summary>

Porque este port funciona por **recompilação estática**: o arquivo `libmain.so` dentro do APK é gerado diretamente a partir do seu `TESV.exe` de PC. Distribuir um APK já compilado redistribuiria código derivado do jogo original (copyright da Bethesda/Microsoft/RAD). Por isso, este repositório mantém apenas o código-fonte aberto, e cada pessoa gera o próprio APK usando sua cópia do jogo.
</details>

<details>
<summary><b>Preciso de Winlator, Mobox ou emulador de Windows?</b></summary>

**Não.** O jogo roda como um aplicativo Android nativo, sem Windows, sem Wine e sem camadas pesadas de emulação de CPU. É por isso que o consumo de bateria, calor e travamentos são muito menores.
</details>

<details>
<summary><b>Funciona tradução em Português (PT-BR) e dublagem?</b></summary>

**Sim!** O port decodifica áudio xWMA nativamente (vozes e músicas funcionam sem NPCs mudos nem estalos) e aplica arquivos de tradução PT-BR inclusive na tela inicial. Basta importar pela aba **Mods**.
</details>

<details>
<summary><b>Posso trazer meus saves do PC?</b></summary>

**Sim.** Copie os arquivos `.ess` do seu PC para `<pasta-do-skyrim>/port/save/Documents/My Games/Skyrim/Saves/` (ou use o restaurador na aba **Saves & Sistema**).
</details>

<details>
<summary><b>Devo usar o driver do sistema (Adreno) ou Turnip no Snapdragon 865?</b></summary>

Nos testes em Snapdragon 865 / Adreno 650, o **driver do sistema Adreno** foi cerca de **47% mais rápido** que o Turnip (45+ FPS vs ~30 FPS na mesma cena), com todas as otimizações TBDR e FP16 ativas. Você ainda pode importar e testar drivers Turnip `.zip` a qualquer momento pela aba **Gráficos**.
</details>

---

## Documentação e Compilação

Para quem quiser entender como tudo funciona ou compilar o próprio APK no PC:

- **[Como funciona por baixo dos panos (Guia para Leigos)](docs/COMO_FUNCIONA.md)** — explicação simples, sem jargões, de como o port traduz Skyrim para Android e como otimizamos o desempenho.
- **[Guia Visual de Câmeras em 3ª Pessoa](docs/CAMERA_3A_PESSOA.md)** — comparativo detalhado dos 4 presets de câmera e parâmetros INI.
- **[Documentação Técnica, Otimizações (`v0.1` → `v0.30`) & Benchmarks](docs/OTIMIZACOES_TECNICAS.md)** — tudo que foi otimizado em CPU/Lifter/DXVK/TBDR/PGO, resultados medidos no Snapdragon 865 e instruções avançadas de build.

<details>
<summary><b>Resumo rápido de compilação no PC (Para Desenvolvedores)</b></summary>

**Requisitos:** Python 3.10+ (`capstone==5.0.9`, `pefile==2024.8.26`), JDK 17+, Android SDK 34, CMake 3.22.1 e **NDK r29 (`29.0.14206865`)**.

```sh
# 1. Coloque TESV.exe, d3dx9_42.dll, binkw32.dll e X3DAudio1_7.dll em GAME/ e gere gen/
LIFT_GAME=skyrim tools/regen_gen.sh GAME

# 2. Compile o APK (gera android/app/build/outputs/apk/debug/app-debug.apk)
cd android
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3
```

Para build completo com **ThinLTO + PGO real no dispositivo + ordenação de símbolos LLD**, consulte [docs/OTIMIZACOES_TECNICAS.md](docs/OTIMIZACOES_TECNICAS.md#compila%C3%A7%C3%A3o-avan%C3%A7ada-thinlto--pgo--exttsp).
</details>

---

## Aviso Legal e Licenças

*The Elder Scrolls*, *Skyrim*, *Bethesda* e todos os nomes e assets relacionados pertencem aos seus respectivos proprietários. Este projeto não é afiliado nem endossado pela Bethesda. Não redistribua binários ou arquivos gerados a partir do executável ou dados do jogo.

- Projeto base e licença: [ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android) · [LICENSE.md](LICENSE.md)
- Componentes de terceiros mantêm suas licenças originais: **SDL2** (zlib), **dxvk-native** (zlib), **libadrenotools** (BSD-3), **FFmpeg** (LGPL/GPL) e **Qualcomm SGSR v1** (BSD-3).
