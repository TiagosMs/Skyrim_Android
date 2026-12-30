<div align="center">

**Idioma / Language:** [English](README.md) · **Português (Brasil)**

# The Elder Scrolls V: Skyrim (2011) para Android — Fork Snapdragon 865

[![Versão](https://img.shields.io/badge/Vers%C3%A3o-0.30-c9a45c?style=for-the-badge)](https://github.com/TiagosMs/Skyrim_Android)
[![Plataforma](https://img.shields.io/badge/Android%209%2B-ARM64-2e7d32?style=for-the-badge)]()
[![Foco](https://img.shields.io/badge/Otimizado%20para-Snapdragon%20865%20%2F%20Adreno%20650-1565c0?style=for-the-badge)]()
[![Recursos](https://img.shields.io/badge/SGSR%20v1%20%7C%20Lock--On%20%7C%20Menu%20In--Game%20%7C%20Mods-6a1b9a?style=for-the-badge)]()

**Jogue *Skyrim* (2011 / Legendary Edition) rodando nativamente em celulares e portáteis Android — sem precisar de emulador de Windows — otimizado para Snapdragon 865 / Adreno 650.**

[Destaques](#-destaques-v030) · [Controles](#-controles-e-atalhos-no-jogo) · [Mods](#-compatibilidade-de-mods) · [Como Conseguir o APK](#-como-conseguir-o-apk) · [Como Instalar](#-como-instalar-e-jogar-no-android) · [FAQ](#-perguntas-frequentes-faq) · [Documentação](#-documentação)

</div>

---

## Créditos ao Criador Original

Este projeto é um fork independente de **[ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android)**, criado por **[@ttom795](https://github.com/ttom795)**.

Todo o mérito pela arquitetura fundamental — a recompilação estática do executável 32-bit de PC para código nativo ARM64, o runtime Win32/D3D9, a integração com `dxvk-native` e o port original para Android — pertence ao criador original.

- Repositório original: [github.com/ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android)
- Discord da comunidade original: [discord.gg/df3cK2JCqs](http://discord.gg/df3cK2JCqs)
- Histórico original de versões: [RELEASES.md](RELEASES.md)

> **Importante:** Este repositório contém **apenas o código-fonte** — nenhum executável, DLL ou arquivo do jogo está incluído. Você precisa fornecer a sua própria cópia de PC de *The Elder Scrolls V: Skyrim* (2011 / Legendary Edition, 32-bit).

---

## Destaques (`v0.30`)

Desenvolvido para entregar uma experiência fluida de console em dispositivos Android ARM64, especialmente **otimizado para Snapdragon 865 / Adreno 650**:

- **Desempenho suave e estável:** mantém **30 FPS cravados em 720p** com ampla folga de CPU (e até **45–55+ FPS** no modo *60 FPS Turbo*), com compilação assíncrona de shaders e ritmo de quadros constante sem travadinhas.
- **Imagem muito mais nítida (Qualcomm SGSR v1):** amplia resoluções menores (como 540p ou 720p) para 1080p em uma única passada na GPU, com nitidez muito superior e custo praticamente nulo de FPS.
- **Lock-On Nativo (`v0.30`):** trava de mira em inimigos estilo *Dark Souls* integrada diretamente ao port (`R3` trava/destrava, Analógico Direito troca de alvo, marcador 3D na tela) — funciona nativamente sem precisar de extensores de script externos.
- **Menu Rápido dentro do jogo (`v0.29`):** mude limite de FPS, Qualcomm SGSR v1, contador de FPS, mudo de áudio, controles e Lock-On **sem fechar o jogo**, além do botão **Salvar e Sair p/ Launcher**, que faz Quicksave automático, grava o cache Vulkan e volta limpo ao menu inicial.
- **Launcher em 5 Abas (estilo console):**
  - **Jogar:** exibe miniatura do último save e inicia em 1 toque.
  - **Gráficos:** perfis prontos de 1 clique (*Bateria 30*, *Equilibrado 30*, *Qualidade 30 SGSR*, *60 FPS Turbo*), resolução, FOV, grama, limitador de FPS e suporte a drivers Vulkan customizados (**Adreno / Turnip**).
  - **Mods:** gerenciador virtual isolado (`port/mods/`) para importar, ativar/desativar, reordenar e verificar conflitos — com suporte completo a traduções (inclusive no Menu Principal) e decodificação nativa de vozes/áudio xWMA.
  - **Controles:** suporte integral a controles físicos, testador visual em tempo real, zona morta, layout Nintendo e overlay touch com ocultação automática.
  - **Saves & Sistema:** backup/restauração de saves em `.zip` e diagnóstico do aparelho.
- **Compatibilidade ampla de cópias de PC:** aceita cópias 32-bit desempacotadas / DRM-free de *Skyrim* (2011 / Legendary Edition), além de cópias Steam desempacotadas.

---

## Controles e Atalhos no Jogo

| Comando | Ação |
|---|---|
| **`Select + Start`** *(ou botão **Voltar** / pílula **`MENU`** no topo)* | Abre / fecha o **Menu Rápido In-Game** |
| **`R3`** *(clique no analógico direito)* | **Travar / Destravar Lock-On** no inimigo *(se não houver alvo na frente, alterna 1ª/3ª pessoa normalmente)* |
| **Analógico Direito** *(toque para esquerda / direita)* | Troca para o próximo inimigo enquanto o Lock-On estiver ativo |
| **`Select + LB`** | Salvar rápido (**Quicksave — F5**) |
| **`Select + RB`** | Carregar rápido (**Quickload — F9**) |
| **`Select + Y`** | Alterna o contador de FPS (`Desligado` → `FPS` → `FPS + ms`) |
| **`Select + X`** | Abre o Console de comandos (`~`) + teclado na tela |

---

## Compatibilidade de Mods

Como o port executa o jogo nativamente em ARM64 (sem emular Windows):

- **O que funciona:**
  - Plugins padrão (`.esp`, `.esm`) e arquivos compactados (`.bsa`)
  - Mods de texturas, modelos 3D (meshes), iluminação, clima e pacotes de áudio/dublagem
  - Substituidores diretos de animações (`.hkx` que substituem animações originais)
  - Arquivos de interface (`.swf`) e traduções de texto/menus
  - Mods com scripts Papyrus puros (que não dependam de funções extras de extensores de script)
- **O que NÃO funciona:**
  - **SKSE** (Skyrim Script Extender) e qualquer mod que dependa de **plugins `.dll` x86** ou funções exclusivas do SKSE
  - Mods feitos para **Special Edition (SE)** ou **Anniversary Edition (AE)** — utilize sempre mods da versão **Skyrim Classic (2011 / Legendary Edition, 32-bit)**

Todos os mods importados pelo launcher ficam isolados em `<pasta-do-jogo>/port/mods/` e podem ser ativados, desativados ou reordenados sem alterar os arquivos originais da pasta `Data/`.

---

## Como Conseguir o APK

### Por que não existe um APK pronto para download aqui?
Este port funciona por **recompilação estática**: a biblioteca nativa dentro do APK (`libmain.so`) é gerada diretamente a partir do seu próprio `TESV.exe` e DLLs de PC. Publicar um APK pronto redistribuiria código derivado do jogo comercial original.

Por isso, **você mesmo gera o seu APK no PC** (Linux, macOS ou Windows via WSL2) em poucos minutos usando a sua cópia de PC do jogo.

### Passo 1 — Separe os 4 arquivos 32-bit do seu Skyrim de PC
Da sua instalação de PC de *The Elder Scrolls V: Skyrim* (2011 / Legendary Edition, 32-bit):
1. `TESV.exe` *(desempacotado / DRM-free; cópias Steam precisam ser desempacotadas antes com o Steamless)*
2. `d3dx9_42.dll` *(versão 32-bit — do DirectX June 2010 Redist / `C:\Windows\SysWOW64`)*
3. `binkw32.dll`
4. `X3DAudio1_7.dll` *(versão 32-bit — do DirectX June 2010 Redist / `C:\Windows\SysWOW64`)*

> *Atenção:* **Special Edition / Anniversary Edition (`SkyrimSE.exe`)** são 64-bit DirectX 11 e **não** funcionam.

### Passo 2 — Instale as ferramentas gratuitas de compilação no PC
- **Python 3.10+** com `capstone==5.0.9` e `pefile==2024.8.26`:
  ```sh
  pip install capstone==5.0.9 pefile==2024.8.26
  ```
- **JDK 17+** (ex.: Eclipse Temurin / OpenJDK 17)
- **Android SDK** (via Android Studio ou `sdkmanager`) com:
  - Android SDK Platform **34**
  - Build-Tools **34**
  - CMake **3.22.1**
  - NDK **r29 (`29.0.14206865`)**

*(No Windows, execute o Passo 3 dentro do **WSL2 / Ubuntu**, e depois execute o Passo 4 no WSL2 ou no PowerShell do Windows.)*

### Passo 3 — Baixe este repositório e gere o código traduzido (`gen/`)
```sh
git clone https://github.com/TiagosMs/Skyrim_Android.git
cd Skyrim_Android
mkdir -p GAME
# Copie TESV.exe, d3dx9_42.dll, binkw32.dll e X3DAudio1_7.dll para dentro de GAME/
LIFT_GAME=skyrim tools/regen_gen.sh GAME
```

### Passo 4 — Compile o APK
```sh
cd android
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3
```
*(Mesmo com o nome `assembleDebug`, o código nativo C/C++ do jogo é sempre compilado com otimização máxima `Release`.)*

Ao terminar, o seu APK pronto estará em:
```
android/app/build/outputs/apk/debug/app-debug.apk
```
Copie o `app-debug.apk` para o seu Android e instale normalmente (ou via `adb install -r app-debug.apk`).

> Quer extrair o desempenho máximo com **ThinLTO + PGO real no aparelho**? Veja [docs/OTIMIZACOES_TECNICAS.md](docs/OTIMIZACOES_TECNICAS.md).

---

## Como Instalar e Jogar no Android

**Requisitos do aparelho:** Android 9+ (64-bit / ARM64), suporte a Vulkan 1.1, 3 GB+ de RAM e ~7 GB livres.

1. **Instale o APK** gerado na seção acima.
2. **Copie os arquivos do jogo do PC** (`TESV.exe`, `d3dx9_42.dll`, `binkw32.dll`, `X3DAudio1_7.dll` e toda a pasta `Data/`) para uma pasta no armazenamento interno fora de `Android/data` (por exemplo: `Armazenamento Interno/Skyrim/`).
   - As DLCs oficiais (`Dawnguard`, `HearthFires`, `Dragonborn`) funcionam normalmente. Recomenda-se desativar `HighResTexturePack01-03.esp` para economizar ~4,7 GB e memória em 32-bit.
3. **Abra o app**, toque em **Selecionar pasta do jogo**, aponte para a pasta do Skyrim e conceda permissão de armazenamento.
4. **Configuração recomendada para Snapdragon 865 / Adreno 650:**
   - Mantenha o **driver Vulkan do sistema (Adreno)** (nos testes foi ~47% mais rápido que Turnip neste port).
   - Escolha **Equilibrado 30** (720p) ou **Qualidade 30 SGSR** (ou **540p + Qualcomm SGSR v1** para taxas de quadros mais altas).
5. Toque em **Jogar**!

*Saves, mods (`port/mods/`), logs e arquivos INI ficam guardados em `<pasta-do-jogo>/port/`, permanecendo intactos ao atualizar o app.*

---

## Perguntas Frequentes (FAQ)

<details>
<summary><b>Preciso de Winlator, Wine ou algum emulador de Windows?</b></summary>

**Não.** Este é um aplicativo Android nativo independente. Não existe camada de Windows, Wine ou emulação de CPU x86 em tempo real, o que reduz muito o aquecimento, consumo de bateria e engasgos.
</details>

<details>
<summary><b>Posso usar meus saves do PC?</b></summary>

**Sim.** Copie seus arquivos `.ess` para `<pasta-do-jogo>/port/save/Documents/My Games/Skyrim/Saves/` (ou restaure um backup `.zip` na aba **Saves & Sistema**).
</details>

<details>
<summary><b>Funciona em outros aparelhos além do Snapdragon 865?</b></summary>

**Sim.** Qualquer dispositivo Android 9+ ARM64 com Vulkan 1.1 pode rodar o port. As otimizações (render passes TBDR para Adreno, shaders FP16, Qualcomm SGSR v1, afinidade de núcleos e PGO) são calibradas especificamente para **Snapdragon 865 / Adreno 650**, trazendo benefícios também para outros chips Snapdragon/Adreno e SoCs ARM64.
</details>

<details>
<summary><b>Devo usar o driver do sistema (Adreno) ou Turnip no Snapdragon 865?</b></summary>

No Snapdragon 865 / Adreno 650, o **driver Adreno do sistema** apresentou cerca de **47% mais desempenho** que o Turnip com todas as otimizações TBDR e FP16 ativas. Você ainda pode importar e testar drivers Turnip `.zip` a qualquer momento na aba **Gráficos**.
</details>

---

## Documentação

- **[Como funciona por baixo dos panos (Guia para Leigos)](docs/COMO_FUNCIONA.md)** · *([English Version](docs/HOW_IT_WORKS.md))*
- **[Otimizações Técnicas (`v0.1` → `v0.30`), Benchmarks e Build PGO Avançado](docs/OTIMIZACOES_TECNICAS.md)** · *([English Version](docs/TECHNICAL_OPTIMIZATIONS.md))*

---

## Aviso Legal e Licenças

*The Elder Scrolls*, *Skyrim*, *Bethesda* e todos os nomes e assets relacionados pertencem aos seus respectivos proprietários. Este projeto não é afiliado nem endossado pela Bethesda. Não redistribua binários ou arquivos gerados a partir do executável ou dados do jogo.

- Projeto base e licença: [ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android) · [LICENSE.md](LICENSE.md)
- Componentes de terceiros mantêm suas licenças originais: **SDL2** (zlib), **dxvk-native** (zlib), **libadrenotools** (BSD-3), **FFmpeg** (LGPL/GPL conforme build) e **Qualcomm SGSR v1** (BSD-3).
