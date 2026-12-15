# OpenSprinkler Pro com sensores RS485 – Guia de montagem e utilização

Este guia descreve uma instalação profissional completa: **OpenSprinkler Pro (DC, Ethernet)** com a
**placa RS485 OpenSprinkler**, sensores de humidade do solo **Truebner SMT100**, um sensor de
temperatura/humidade do ar **Truebner TH100**, uma caixa de derivação **TrueCon100** e um sensor de chuva **Hunter Rain-Clik**.

Páginas relacionadas: [Configuração do sensor analógico](analog-sensor-config-pt.md), [Automação de sensores e monitores](sensor-automation-pt.md),
[OpenSprinkler Pro](opensprinklerpro_pt.md).

!!! tip "Referência rápida (PDF, 2 páginas)"
    [Descarregar a referência rápida (inglês)](assets/rs485-pro-kit/rs485-pro-kit-quickref-en.pdf) ·
    [Referência rápida (alemão)](assets/rs485-pro-kit/rs485-pro-kit-quickref-de.pdf)

## 1. Componentes

| Qtd. | Componente | Função |
|---|---|---|
| 1 | OpenSprinkler Pro, variante DC, Ethernet + antena externa | Controlador, 8 sectores, entradas de sensor SN1/SN2, barramento de expansão EXT |
| 1 | Fonte de alimentação DC + cabo adaptador 7,5–12 V DC (ADPK12VDC) | Alimentação do controlador e das válvulas |
| 1–2 | Placa RS485 OpenSprinkler (adaptador RS485 Truebner) | I²C → RS485/Modbus RTU, 4 blocos de terminais |
| 4 | Truebner SMT100 (RS485 Modbus) | Humidade do solo, temperatura do solo, permitividade |
| 1 | Truebner TH100 (RS485 Modbus) | Temperatura do ar e humidade relativa |
| 1 | Truebner TrueCon100 (RS485) | Caixa de derivação de campo, até 10 sensores num único cabo de barramento |
| 1 | Hunter Rain-Clik | Contacto de chuva em SN1 |
| 2+2 | Suportes para calha DIN V4 | Montagem em calha DIN do Pro e da placa RS485 |
| 20 | Conectores de gel 3M 314 | Ligação estanque das válvulas na caixa de válvulas |

!!! warning "Apenas uma placa RS485 por controlador"
    A placa RS485 tem o endereço I²C fixo `0x4C`. O firmware controla **uma** placa por
    controlador. Uma segunda placa no mesmo controlador não é detetada e pode perturbar o
    barramento I²C. **Os quatro blocos de terminais de uma placa são o mesmo barramento** e servem em conjunto até
    64 sensores, pelo que quatro SMT100 e o TH100 cabem numa só placa. Se o seu kit contiver uma segunda
    placa, guarde-a como sobressalente ou utilize-a num segundo controlador.

## 2. Esquema de ligações

![Esquema de ligações](assets/rs485-pro-kit/wiring.svg)

## 3. Esquema de alimentação

![Distribuição da alimentação](assets/rs485-pro-kit/power.svg)

- O controlador é alimentado em **DC (7,5–24 V)** pela fonte de alimentação. A mesma tensão é
  comutada para as saídas dos sectores, por isso escolha a tensão da fonte de acordo com as bobinas das válvulas
  (a variante DC também aciona válvulas normais de 24 V AC).
- A placa RS485 obtém os 5 V e o I²C a partir do **barramento EXT** do controlador (cabo plano). Não precisa
  de alimentação separada.
- O lado do barramento da placa RS485 é **isolado galvanicamente**. A alimentação dos sensores (+5 V nos
  blocos de terminais) só é ligada durante uma medição (cerca de 1 s de aquecimento), pelo que os
  sensores quase não consomem energia entre leituras.
- O Rain-Clik é um contacto passivo e só precisa de **SN1 + GND**.

## 4. Montagem

1. **Fixação.** Encaixe dois suportes para calha DIN V4 no OpenSprinkler Pro e dois na placa RS485
   e encaixe ambos na calha DIN. Deixe espaço para o cabo plano e para os bucins.
2. **Cabo plano.** Com a alimentação desligada, ligue a placa RS485 ao conector **EXT** do
   Pro. Verifique a orientação (pino 1 / marcação vermelha em ambos os lados).
3. **Ethernet e antena.** Ligue o cabo de rede. Aparafuse a antena externa na tomada
   SMA; ela é usada para WiFi/BLE/Zigbee mesmo com a Ethernet ativa.
4. **Válvulas.** Ligue o fio comum de todas as válvulas a **COM** e o segundo fio de cada válvula ao
   sector **1 … 8**. Na caixa de válvulas, una os fios com os conectores de gel 3M 314
   (não descarnar o isolamento, introduzir os fios até ao fim, pressionar a tampa com um alicate).
5. **Rain-Clik.** Ligue os dois fios a **SN1** e **GND**. **Nunca ligar a COM.**
6. **Cabo de barramento.** A partir da **porta 1** da placa RS485, passe um cabo com um par entrançado para A/B mais
   dois fios para +5 V e GND (p. ex. LiYCY 2×2×0,5 mm² ou cabo CAT de exterior) até ao TrueCon100.
   Comprimento total de cabo por barramento até 300 m. Coloque o cabo num tubo de proteção, não junto a cabos de rede elétrica.
7. **TrueCon100.** Ligue o cabo de barramento de entrada aos terminais de entrada e cada SMT100 a uma
   saída (+ / GND / A / B, todos em paralelo). Feche a caixa de forma estanque.
8. **TH100.** Ligue o TH100 diretamente à **porta 2** da placa RS485 (ou a uma saída livre do TrueCon100).
   Monte-o à sombra, a 1,5–2 m do solo, dentro do seu abrigo contra radiação.
9. **Instalação dos SMT100.** Introduza os sensores na vertical ou na horizontal em solo não revolvido na
   zona radicular (normalmente a 10–20 cm de profundidade), com contacto total com o solo e sem bolsas de ar. Não os instale
   diretamente junto a um gotejador.

**Cores dos fios SMT100 / TH100 (Truebner):** castanho = alimentação +, branco = GND, verde = RS485 **A**,
amarelo = RS485 **B**. Verifique sempre a etiqueta ou a ficha técnica do seu lote de sensores. Se um sensor não
responder, troque A e B como primeiro teste.

!!! note "Terminação"
    A placa RS485 já contém uma resistência de terminação de 120 Ω. Para cabos curtos (< 50 m)
    não é necessário mais nada. Para cabos longos, acrescente 120 Ω entre A e B na extremidade oposta (no TrueCon100).

## 5. Colocação em funcionamento

1. Ligue a fonte de alimentação. O ecrã OLED mostra o endereço IP (Ethernet).
2. Abra a interface web ou a **app OpenSprinklerASB** e inicie sessão. Atualize o firmware através de
   **Atualização online (Online Update)** se for proposta uma versão mais recente.
3. **Sensor de chuva:** *Editar Opções (Edit Options) → Sensores → Tipo do sensor 1 = Chuva (Rain)*, defina **Normalmente aberto (Normally Open) = desligado**
   (o Rain-Clik está fechado quando seco). Teste com o botão de teste do Rain-Clik (manter premido ≥ 30 s).
4. **Verificar a placa RS485:** depois de criado o primeiro sensor RS485, o diagnóstico do sensor não pode
   indicar *sem adaptador RS485* (`RS485_NO_ADAPTER`). Se indicar, verifique o cabo plano.

### 5.1 Atribuir endereços Modbus (um sensor de cada vez)

Os sensores Truebner novos são normalmente fornecidos com o endereço Modbus **1**. Cada sensor no barramento
precisa do seu próprio endereço. Plano recomendado:

| Sensor | Endereço Modbus |
|---|---|
| SMT100 n.º 1 … n.º 4 | 1, 2, 3, 4 |
| TH100 | 10 |

1. Ligue **apenas um sensor** ao barramento (desligue os outros no TrueCon100).
2. Em *Configuração do sensor analógico (Analog Sensor Config)* adicione um sensor do tipo *Truebner SMT100 RS485 Modbus, moisture mode*
   (TH100: *Truebner TH100 RS485 Modbus, humidity mode*).
3. Introduza o novo endereço em **Modbus ID** e prima **Definir ID Modbus SMT100 (Set SMT100 Modbus ID)**. Confirme.
4. Identifique o cabo do sensor com o endereço, ligue o sensor seguinte e repita.

!!! tip "Firmware 2.4.0(231) e posterior: alterar o endereço de um único sensor"
    Um sensor cujo endereço atual é conhecido pode ser reendereçado enquanto os outros sensores permanecem
    ligados: com o **Assistente de sensores** da app (opção *O sensor tem um endereço conhecido*) ou com
    `/sa?pw=...&nr=<sensor>&id=<novo>&from=<atual>`. Apenas o broadcast para um sensor em estado de fábrica
    ou com endereço desconhecido continua a exigir que ele esteja sozinho no barramento. Para SMT100 em
    substrato, o assistente cria também o sensor de umidade do substrato, ver [Crop Steering](crop-steering-pt.md).

### 5.2 Criar os sensores

| Nome (exemplo) | Tipo | Modbus ID | Intervalo |
|---|---|---|---|
| Humidade canteiro 1 | Truebner SMT100 RS485 Modbus, moisture mode | 1 | 300 s |
| Temp. solo canteiro 1 | Truebner SMT100 RS485 Modbus, temperature mode | 1 | 900 s |
| Humidade canteiros 2–4 | … moisture mode | 2, 3, 4 | 300 s |
| Humidade do ar | Truebner TH100 RS485 Modbus, humidity mode | 10 | 300 s |
| Temperatura do ar | Truebner TH100 RS485 Modbus, temperature mode | 10 | 300 s |

Ative **Registo (Log)** para os gráficos de histórico. A humidade e a temperatura do mesmo SMT100 são duas entradas
de sensor com o mesmo Modbus ID. Opcionalmente, crie um **grupo de sensores** (mín./máx./média) sobre vários
sensores de humidade.

## 6. Utilizar os sensores para a rega

- **Ajustes de programa (Program Adjustments):** associe um sensor de humidade a um programa. Defina valores *mín./máx.*: abaixo de
  *mín.* o programa funciona a 100 % (ou mais), acima de *máx.* é reduzido a 0 %. Exemplo para solo franco-arenoso:
  mín. 15 %, máx. 30 % VWC.
- **Monitores (Monitorização e controlo):** p. ex. parar ou bloquear um sector quando a humidade ultrapassa 35 %, ou avisar quando a temperatura do ar
  desce abaixo de 2 °C (geada). Ver [Automação de sensores e monitores](sensor-automation-pt.md).
- O Rain-Clik funciona de forma independente através de SN1 e para todos os sectores que não tenham
  *Ignorar Sensor 1 (Ignore Sensor 1)* ativado.

## 7. Resolução de problemas

| Sintoma | Verificação |
|---|---|
| Diagnóstico: sem adaptador RS485 | Orientação do cabo plano, apenas uma placa RS485 ligada, reiniciar o controlador |
| Um sensor não mostra valor | A/B trocados, endereço errado ou duplicado, +5 V/GND no TrueCon100, comprimento do cabo |
| Todos os sensores falham | Curto-circuito no cabo de barramento, água no TrueCon100, terminação em ambas as extremidades de um cabo curto |
| Valores de humidade errados | Bolsas de ar à volta do sensor, sensor em gravilha ou diretamente junto ao gotejador |
| O Rain-Clik não reage | Tipo SN1 = Chuva, Normalmente aberto = desligado, ligação SN1 + GND |

Detalhes de hardware e API para os tipos RS485: [Configuração do sensor analógico](analog-sensor-config-pt.md).
