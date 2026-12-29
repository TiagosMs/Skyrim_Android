# Guia Visual — Câmera em 3ª Pessoa no Skyrim (Sem SKSE / 0 FPS)

Simulação visual dos 4 posicionamentos de câmera incluídos nativamente no **Launcher** (**Gráficos → Câmera 3ª Pessoa**) e no **Menu In-Game** (`Select + Start`). Todos funcionam apenas ajustando `[Camera]` e `[Combat]` no `Skyrim.ini`, com **0 impacto no desempenho** e compatibilidade total com **Lock-On Nativo (`v0.30`)**, **Wildcat**, **Mortal Enemies**, **360 Walk and Run Plus** e **Proper Aiming**.

---

## Comparativo Rápido

| Estilo | Posição do Personagem | Visão Periférica | Melhor para |
|---|---|---|---|
| **0. Vanilla (Original 2011)** | Centro da tela (tampa a mira) | Média | Referência original |
| **1. Ação Moderna / Witcher *(Padrão)*** | Terço esquerdo (sobre o ombro direito) | Alta (afasta ao sacar arma) | Combate equilibrado + arco/magia + exploração |
| **2. God of War (Ombro Próximo)** | Grande à esquerda, bem próximo | Baixa/Média | Imersão cinematográfica e duelos 1v1 |
| **3. Souls / Elden Ring (Afastada)** | Corpo inteiro centralizado, câmera recuada | Máxima | Lutas contra grupos, esquivas manuais e leitura de ataques |

---

## 0. Vanilla (Skyrim Original 2011)

![Câmera Vanilla Skyrim 2011](../images/camera/0_vanilla.jpg)

- **Como funciona:** personagem centralizado atrás da retícula de mira.
- **Ponto fraco:** as costas e a cabeça tampam inimigos à frente e dificultam mirar flechas e magias em 3ª pessoa.

---

## 1. Ação Moderna / The Witcher *(Padrão Recomendado)*

![Câmera Ação Moderna / Witcher](../images/camera/1_acao_moderna.jpg)

- **Como funciona:** desloca o personagem para o terço esquerdo da tela (câmera sobre o ombro direito), deixando a mira 100% livre. Ao sacar a arma, a câmera afasta suavemente (`fOverShoulderCombatAddY=-50.0`) para você enxergar inimigos flanqueando.
- **Ideal para:** uso geral combinando exploração, arco/magia e combate com Lock-On.

```ini
[Camera]
fOverShoulderPosX=24.0
fOverShoulderPosZ=-6.0
fOverShoulderCombatPosX=26.0
fOverShoulderCombatPosZ=-4.0
fOverShoulderCombatAddY=-50.0
fOverShoulderHorsePosX=30.0
fOverShoulderHorsePosZ=10.0
fVanityModeMinDist=115.0
fVanityModeMaxDist=420.0
fMouseWheelZoomSpeed=10.0
fActorFadeOutLimit=18.0
bDisableAutoVanityMode=1

[Combat]
f1PArrowTiltUpAngle=0.7
f3PArrowTiltUpAngle=0.7
f1PBoltTiltUpAngle=0.7
f3PBoltTiltUpAngle=0.7
```

---

## 2. God of War / Ombro Próximo

![Câmera God of War / Ombro Próximo](../images/camera/2_god_of_war.jpg)

- **Como funciona:** câmera bem colada no ombro direito, enquadrando da cintura/peito para cima, estilo *God of War (2018)* e *Resident Evil*.
- **Ponto forte:** sensação pesada de impacto e máxima imersão em corredores e dungeons.
- **Ponto fraco:** visão lateral mais fechada contra múltiplos inimigos.

```ini
[Camera]
fOverShoulderPosX=34.0
fOverShoulderPosZ=-10.0
fOverShoulderCombatPosX=36.0
fOverShoulderCombatPosZ=-8.0
fOverShoulderCombatAddY=-15.0
fOverShoulderHorsePosX=34.0
fOverShoulderHorsePosZ=8.0
fVanityModeMinDist=85.0
fVanityModeMaxDist=320.0
fMouseWheelZoomSpeed=10.0
fActorFadeOutLimit=12.0
bDisableAutoVanityMode=1

[Combat]
f1PArrowTiltUpAngle=0.7
f3PArrowTiltUpAngle=0.7
f1PBoltTiltUpAngle=0.7
f3PBoltTiltUpAngle=0.7
```

---

## 3. Souls / Elden Ring *(Afastada)*

![Câmera Souls / Elden Ring](../images/camera/3_souls_elden_ring.jpg)

- **Como funciona:** câmera mais alta e recuada no combate (`CombatAddY=-85.0`, `CombatPosZ=10.0`), mantendo o corpo inteiro visível e abrindo o campo de visão ao redor do personagem.
- **Ponto forte:** excelente para ler animações de ataque de vários inimigos e desviar andando/correndo com **Lock-On + Mortal Enemies + Wildcat**.

```ini
[Camera]
fOverShoulderPosX=10.0
fOverShoulderPosZ=4.0
fOverShoulderCombatPosX=0.0
fOverShoulderCombatPosZ=10.0
fOverShoulderCombatAddY=-85.0
fOverShoulderHorsePosX=15.0
fOverShoulderHorsePosZ=15.0
fVanityModeMinDist=130.0
fVanityModeMaxDist=520.0
fMouseWheelZoomSpeed=10.0
fActorFadeOutLimit=22.0
bDisableAutoVanityMode=1

[Combat]
f1PArrowTiltUpAngle=0.7
f3PArrowTiltUpAngle=0.7
f1PBoltTiltUpAngle=0.7
f3PBoltTiltUpAngle=0.7
```

---

## Dica: ajustar zoom em tempo real no controle
Segure **`R3`** *(quando não estiver travado em um inimigo)* e mova o **analógico esquerdo para cima/baixo** para aproximar ou afastar a câmera na hora.

← [Voltar para a página principal](../README.md)
