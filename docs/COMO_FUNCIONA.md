# Como o Port Funciona por Baixo dos Panos (Guia para Leigos)

Este guia explica, em linguagem simples e sem jargão pesado, **como o Skyrim de PC consegue rodar nativamente no Android**, por que ele é mais leve que emuladores tradicionais e o que nossas otimizações fazem na prática.

---

## 1. O que é a "Engine" de um jogo?

Pense em um jogo como um **restaurante inteiro**:
- Os **arquivos do jogo (`Data/`, mapas, texturas, músicas, diálogos, missões)** são os **ingredientes e o cardápio**.
- A **Engine (`TESV.exe` — a Creation Engine da Bethesda)** é a **cozinha inteira funcionando**: fogões, cozinheiros, regras e receitas executadas em tempo real.

Dentro do `TESV.exe` do Skyrim existem **90.390 funções** (pequenas engrenagens trabalhando juntas) que cuidam de tudo ao mesmo tempo:
- **Física e animações (Havok):** gravidade, espadas batendo, corpos caindo, dragões voando e cavalos.
- **Inteligência Artificial:** rotina dos NPCs (acordar, trabalhar, lutar, reagir a crimes).
- **Scripts (Papyrus):** lógica de missões, diálogos, magias e eventos da história.
- **Interface, Áudio, Rostos (FaceGen), Iluminação e Saves (`.ess`).**

---

## 2. Como o `Skyrim_Android` roda no celular sem Windows?

O Skyrim de 2011 foi criado para **PC (Windows + processador x86 + gráficos DirectX 9)**. O Android usa outra língua: **processador ARM64 + gráficos Vulkan**.

Em vez de emular um PC inteiro ao vivo (o que desperdiça muita bateria e CPU), este port usa **recompilação estática**:

1. **Na compilação (feita uma única vez no PC):** o recompilador lê as 90.390 funções do `TESV.exe` e traduz o código diretamente para a língua nativa do processador do celular (**ARM64**).
2. **Na hora de jogar (no Android):**
   - A **CPU do celular** executa o jogo diretamente, sem emulador.
   - Quando o jogo pede algo do Windows (abrir arquivo, tocar áudio, ler controle), o nosso **runtime nativo** responde direto pelo Android.
   - Quando o jogo manda desenhar gráficos em **DirectX 9**, o **DXVK** traduz esses pedidos em tempo real para **Vulkan**, que a placa gráfica do celular (**GPU Adreno**) desenha na tela.

```mermaid
flowchart LR
    A["Skyrim Original (90.390 funções traduzidas para ARM64)"] --> B["Runtime Nativo Android (Áudio, Controles, Mods, Lock-On)"]
    A --> C["Ponte Gráfica D3D9"]
    C --> D["DXVK + SGSR v1 (DirectX 9 -> Vulkan)"]
    D --> E["GPU Mobile (Desenha na tela)"]
```

---

## 3. Por que otimizar em vez de reescrever a engine do zero?

Reescrever manualmente todas as 90.390 funções de uma engine complexa como a do Skyrim levaria mais de uma década (como exemplo, o famoso *OpenMW*, para o *Morrowind* de 2002 — muito mais simples — levou 15+ anos com centenas de programadores) e ainda quebraria compatibilidade com saves e mods antigos.

Por isso, seguimos a **estratégia cirúrgica**:
- Mantemos **~95% do código original do Skyrim intacto** (garantindo que missões, física, saves de PC e mods funcionem normalmente).
- Reescrevemos e otimizamos em ARM64 nativo apenas os **~5% críticos** onde o jogo realmente gasta mais CPU, memória e GPU:
  1. **Tradutor gráfico ajustado para GPUs de celular (TBDR Adreno 650):** evita gravar e recarregar dados temporários de sombra/profundidade na memória RAM a cada quadro.
  2. **Substituição cirúrgica de funções lentas (HLE):** as funções que o jogo repete bilhões de vezes (textos, buscas de arquivos, cálculos de som, travas de memória) foram trocadas por versões nativas ultrarrápidas em ARM64.
  3. **Perfilamento real no aparelho (PGO):** o compilador observou o jogo rodando de verdade em Whiterun e reorganizou as funções mais usadas juntas no início da memória para o processador acessá-las instantaneamente.
  4. **Anti-Stutter + Metrônomo + Qualcomm SGSR v1:** compila efeitos gráficos em segundo plano sem travar, entrega quadros em ritmo exato (33,3 ms a 30 FPS) e amplia a imagem com nitidez em uma única passada leve.
  5. **Recursos nativos exclusivos (sem precisar de SKSE):** como o **Menu Rápido In-Game (`v0.29`)** e o **Lock-On estilo Dark Souls (`v0.30`)**, rodando direto em ARM64 dentro do próprio runtime do port.

---

← [Voltar para a página principal](../README.md) · [Ver detalhes técnicos completos (Engenharia e Benchmarks)](OTIMIZACOES_TECNICAS.md)
