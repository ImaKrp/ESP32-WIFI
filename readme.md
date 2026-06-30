# ESP32 Temp Monitor — Blynk IoT

Sistema de monitoramento ambiental com **ESP32 + DHT22** conectado à nuvem **Blynk IoT** por **Wi-Fi WPA2-Enterprise (eduroam)**. O firmware publica temperatura, umidade, mínimos/máximos e qualidade de sinal em *datastreams* (pinos virtuais), e recebe comandos do dashboard Blynk para controlar **dois LEDs simples**, um **LED RGB**, resetar mín/máx e navegar pelas telas do LCD.

> **Opção escolhida: A — Blynk.** A comunicação ESP32 ↔ nuvem usa o protocolo Blynk sobre Wi-Fi. O painel é o próprio **app Blynk IoT (iOS/Android)** e/ou o **Blynk Web Console** — não há aplicativo próprio nesta versão.

| Item             | Detalhe                                                                    |
| ---------------- | -------------------------------------------------------------------------- |
| Firmware         | [`main.ino`](main.ino) (Arduino + `BlynkSimpleEsp32`)                       |
| Plataforma       | Blynk IoT — Template `ESP32` (`TMPL2jCnnmG8U`)                              |
| Conectividade    | Wi-Fi **WPA2-Enterprise (eduroam)** via `esp_eap_client`                    |
| Dashboard        | App Blynk IoT (iOS/Android) ou Blynk Web Console                            |
| Credenciais      | [`secrets.h`](secrets.h.example) (Auth Token + eduroam), **não versionado** |
| Simulação        | [Wokwi](https://wokwi.com/projects/467110579728796673) (mesmo esquema de ligações) |

> **Segurança das credenciais:** o Auth Token do Blynk e o usuário/senha do eduroam **não ficam no código-fonte**. Eles são lidos de `secrets.h`, que está no `.gitignore`. Use [`secrets.h.example`](secrets.h.example) como modelo.

---

## Índice

1. [Funcionalidades](#1-funcionalidades)
2. [Estrutura do repositório](#2-estrutura-do-repositório)
3. [Hardware e pinagem](#3-hardware-e-pinagem)
4. [Visão geral da arquitetura](#4-visão-geral-da-arquitetura)
5. [Firmware — Diagrama de classes](#5-firmware--diagrama-de-classes)
6. [Firmware — Fluxograma (setup, loop e callbacks)](#6-firmware--fluxograma-setup-loop-e-callbacks)
7. [Estrutura de dados — Datastreams Blynk](#7-estrutura-de-dados--datastreams-blynk)
8. [Credenciais e sincronização de estado](#8-credenciais-e-sincronização-de-estado)
9. [Configuração do Blynk (template e token)](#9-configuração-do-blynk-template-e-token)
10. [Compilação e gravação do Firmware](#10-compilação-e-gravação-do-firmware)
11. [Uso e dashboard](#11-uso-e-dashboard)
12. [Limitações conhecidas](#12-limitações-conhecidas)
13. [Solução de problemas](#13-solução-de-problemas)

---

## 1. Funcionalidades

- Leitura de **temperatura (°C e °F)** e **umidade** do DHT22, publicada na nuvem a cada **1 s**.
- Registro contínuo de **mínimos e máximos** de temperatura e umidade, com comando de reset remoto.
- Médias por minuto mantidas internamente (vetor de 60 posições = última hora) para cálculo agregado.
- Controle remoto pelo dashboard de **dois LEDs simples** e de um **LED RGB** (R/G/B independentes via PWM).
- **Switch físico de bloqueio**: quando ativo, ignora a escrita remota nos LEDs simples (o estado físico prevalece e é reenviado à nuvem).
- Indicador de **RSSI** do Wi-Fi publicado a cada 1 s.
- **LCD I2C 16x2** com 5 telas rotativas (°C, °F, mín/máx temp, mín/máx umidade, status de rede/RSSI).
- Botões físicos para trocar de tela e resetar mín/máx; switches para LEDs e unidade.
- **Sincronização de estado no boot**: ao conectar, o ESP32 puxa os últimos valores salvos na plataforma (`Blynk.syncAll()`), evitando divergência entre o estado físico e o exibido no app.
- **Reconexão automática não-bloqueante**: a conexão Wi-Fi/Blynk é gerida por uma máquina de estados (`INICIALIZANDO → CONECTANDO → CONECTADO → RECONECTANDO`); se a rede cair, o dispositivo tenta reconectar periodicamente enquanto sensores, LCD e botões seguem funcionando normalmente.

---

## 2. Estrutura do repositório

```
.
├── main.ino             Firmware completo (Blynk, Wi-Fi eduroam, DHT22, LCD, LEDs, switches)
├── secrets.h            Credenciais reais (Auth Token + eduroam) — NÃO versionado (.gitignore)
├── secrets.h.example    Modelo de credenciais para copiar como secrets.h
├── .gitignore           Ignora secrets.h e artefatos de build
└── README.md
```

---

## 3. Hardware e pinagem

| Função                        | GPIO           | Observação                                               |
| ----------------------------- | -------------- | -------------------------------------------------------- |
| DHT22 (dados)                 | 18             | Sensor de temperatura/umidade                            |
| LED 1                         | 2              | LED simples (digital)                                    |
| LED 2                         | 15             | LED simples (digital)                                    |
| LED RGB — R / G / B           | 17 / 16 / 4    | PWM via `ledc` (5 kHz, 8 bits); ânodo comum configurável |
| Botão "Tela"                  | 26             | Avança a tela do LCD                                     |
| Botão "Reset"                 | 27             | Reseta mínimos e máximos                                 |
| Switch 1 — Bloqueio remoto    | 34             | Bloqueia escrita remota dos LEDs                         |
| Switch 2 — LED 1              | 32             | Liga/desliga LED 1 fisicamente                           |
| Switch 3 — LED 2              | 35             | Liga/desliga LED 2 fisicamente                           |
| Switch 4 — Unidade do gráfico | 33             | Alterna °C / °F                                          |
| LCD I2C 16x2                  | SDA/SCL padrão | Endereço `0x27`, clock 100 kHz                           |

Parâmetros de tempo (definidos no firmware): leitura do DHT a cada **2 s**, envio de telemetria à nuvem a cada **1 s**, rotação automática do LCD a cada **3 s**, slot do histórico a cada **60 s** (vetor de 60 posições = 1 h), debounce de **40 ms**.

Se o LED RGB for de ânodo comum, defina `RGB_COMMON_ANODE` como `true` no topo do `.ino`.

---

## 4. Visão geral da arquitetura

```mermaid
flowchart LR
    subgraph ESP["ESP32 (Firmware Blynk)"]
        DHT["Sensor DHT22"]
        LCD["LCD I2C 16x2"]
        LEDS["LED1 / LED2 / RGB"]
        SW["Switches + Botoes"]
        CLI["Cliente Blynk (BlynkSimpleEsp32)"]
        DHT --> CLI
        SW --> CLI
        CLI --> LEDS
        CLI --> LCD
    end

    subgraph CLOUD["Blynk IoT Cloud"]
        DS["Datastreams (Virtual Pins V0..V18)"]
    end

    subgraph APP["Dashboard Blynk"]
        UI["App movel / Web Console (widgets)"]
    end

    ESP <-->|"Wi-Fi WPA2-Enterprise (eduroam)"| CLOUD
    CLOUD <-->|"Telemetria / Comandos"| APP
```

---

## 5. Firmware — Diagrama de classes

O firmware é C/C++ (Arduino), de organização procedural. A "orientação a objetos" aparece nos objetos das bibliotecas (`WiFiClient`/Blynk, `DHT`, `LiquidCrystal_I2C`, `BlynkTimer`) e no `struct Button`; a lógica de aplicação opera sobre um **estado global** e reage a *callbacks* Blynk (`BLYNK_CONNECTED`, `BLYNK_WRITE`).

```mermaid
classDiagram
    class BlynkEsp32 {
        +config(authToken)
        +connect(timeout)
        +run()
        +connected() bool
        +virtualWrite(vpin, value)
        +syncAll()
    }
    class BlynkTimer {
        +setInterval(ms, cb)
        +run()
    }
    class DHT {
        +begin()
        +readTemperature()
        +readHumidity()
    }
    class LiquidCrystal_I2C {
        +init() backlight() clear()
        +setCursor() print()
    }
    class Button {
        +uint8_t pin
        +bool stable
        +bool lastRaw
        +uint32_t tMs
    }
    class EstadoGlobal {
        +float curTempC curTempF curHum
        +float min/max de Temp e Umidade
        +float histTemp[60] histHum[60]
        +bool led1On led2On
        +uint8_t rgbR rgbG rgbB
        +bool swBlock swLed1 swLed2 swUnit
        +uint8_t lcdScreen
        +int curRssi
        +char eapIdentity[] eapPassword[]
    }
    class BlynkCallbacks {
        +BLYNK_CONNECTED() syncAll
        +BLYNK_WRITE(VP_LED1/LED2)
        +BLYNK_WRITE(VP_R/G/B)
        +BLYNK_WRITE(VP_RESET/NEXT)
    }

    BlynkEsp32 ..> BlynkCallbacks : dispara
    BlynkCallbacks ..> EstadoGlobal : atualiza
    BlynkTimer ..> EstadoGlobal : sendTelemetry()
    DHT ..> EstadoGlobal : readSensor()
    EstadoGlobal ..> LiquidCrystal_I2C : renderLcd()
    EstadoGlobal ..> BlynkEsp32 : virtualWrite()
```

### Principais funções do firmware

| Elemento                                        | Responsabilidade                                                                                                              |
| ----------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------- |
| `loadCreds()`                                   | Copia identidade/senha do eduroam de `secrets.h` para os buffers usados na conexão.                                          |
| `beginWifiConnect()`                            | Dispara **uma** tentativa de conexão ao eduroam (configura `esp_eap_client` e chama `WiFi.begin`), sem bloquear.             |
| `netTask()`                                     | Máquina de estados de rede (não-bloqueante): gerencia timeout, reconexão periódica e chama `Blynk.run()` quando conectado.   |
| `readSensor()`                                  | Lê o DHT22, calcula °C/°F/umidade, atualiza mín/máx e acumula valores para a média do histórico.                             |
| `pushHistorySlot()`                             | Insere a média do último minuto no vetor circular de 60 posições (mantido em memória).                                       |
| `sendTelemetry()`                               | A cada 1 s, publica temperatura, umidade, mín/máx e RSSI nos datastreams (ESP32 → nuvem).                                    |
| `sendStateToBlynk()` / `sendLedsToBlynk()`      | Publicam o estado de switches/flags/tela e o estado dos LEDs simples na nuvem.                                               |
| `BLYNK_CONNECTED()`                             | Ao conectar, chama `Blynk.syncAll()` para puxar o estado salvo na plataforma, depois envia estado e tela atuais.            |
| `BLYNK_WRITE(VP_LED1/LED2)`                     | Recebe comando do app; ignora se o Switch 1 (bloqueio) estiver ativo e reenvia o estado físico para confirmação.            |
| `BLYNK_WRITE(VP_R/VP_G/VP_B)`                   | Recebe cada componente de cor e aplica no RGB via PWM (`ledcWrite`).                                                         |
| `BLYNK_WRITE(VP_RESET/VP_NEXT)`                 | Comandos: reset de mín/máx e avançar a tela do LCD.                                                                          |
| `setRgb()` / `setLed1()` / `setLed2()`          | Aplicam o estado nos pinos (RGB por PWM, LEDs por nível digital).                                                            |
| `renderLcd()` / `nextScreen()` / `goToScreen()` | Renderização e navegação das 5 telas do LCD.                                                                                 |
| `readSwitches()` / `pressedEdge()`              | Leitura com debounce dos switches e botões físicos.                                                                          |

---

## 6. Firmware — Fluxograma (setup, loop e callbacks)

### `setup()`

```mermaid
flowchart TD
    A["Inicio / Serial 115200"] --> B["Configura GPIOs (LEDs, PWM RGB, botoes, switches)"]
    B --> C["Inicializa I2C + LCD (tela 'Iniciando...')"]
    C --> D["dht.begin()"]
    D --> E["1a leitura do sensor + resetMinMax()"]
    E --> F["Le estado inicial dos switches e aplica LED1/LED2"]
    F --> G["goToScreen(0)"]
    G --> H["loadCreds() (le secrets.h)"]
    H --> I["Blynk.config(AUTH_TOKEN) (apenas registra o token)"]
    I --> J["netState = INICIALIZANDO (conexao delegada ao loop)"]
    J --> K["timer.setInterval(1s, sendTelemetry) + inicializa timers"]
```

### `loop()` (cooperativo, baseado em `millis()`)

```mermaid
flowchart TD
    L["loop()"] --> R0["netTask() (maquina de estados Wi-Fi/Blynk) + timer.run()"]
    R0 --> B1{"Botao Tela pressionado?"}
    B1 -->|sim| B1a["nextScreen()"]
    R0 --> B2{"Botao Reset pressionado?"}
    B2 -->|sim| B2a["resetMinMax() + renderLcd()"]
    R0 --> SW["readSwitches() (bloqueio, LED1, LED2, unidade)"]
    SW --> T1{"passou 2 s (DHT)?"}
    T1 -->|sim| T1a["readSensor() + renderLcd()"]
    T1 --> T2{"passou 60 s (historico)?"}
    T2 -->|sim| T2a["pushHistorySlot(media do minuto)"]
    T2 --> T3{"passou 3 s (LCD auto)?"}
    T3 -->|sim| T3a["nextScreen() (rotacao)"]
    T3a --> L
```

> A telemetria (publicação em V0–V7) é disparada pelo `BlynkTimer` a cada 1 s, em paralelo ao `loop()`.

### Callbacks Blynk (assíncronos, disparados pela biblioteca)

```mermaid
flowchart TD
    subgraph Conexao["BLYNK_CONNECTED()"]
        C1["Blynk.syncAll(): puxa estado salvo na plataforma"]
        C2["sendStateToBlynk() + virtualWrite(VP_SCREEN)"]
    end
    subgraph Escritas["BLYNK_WRITE() (nuvem -> ESP32)"]
        W1["VP_LED1 / VP_LED2: liga/desliga (bloqueado pelo Switch 1)"]
        W2["VP_R / VP_G / VP_B: aplica cor via PWM"]
        W3["VP_RESET: reseta min/max"]
        W4["VP_NEXT: proxima tela do LCD"]
    end
```

### Máquina de estados de conexão (`netTask()`)

A conexão é **não-bloqueante**: `netTask()` é chamada a cada `loop()` e avança entre os estados sem `delay()`, de modo que sensores, LCD e botões continuam respondendo mesmo offline. O `Blynk.run()` só é chamado no estado **CONECTADO**.

```mermaid
stateDiagram-v2
    [*] --> INICIALIZANDO
    INICIALIZANDO --> CONECTANDO : beginWifiConnect() (WiFi.begin)
    CONECTANDO --> CONECTADO : WiFi associado (WL_CONNECTED)
    CONECTANDO --> RECONECTANDO : timeout 15 s sem associar
    CONECTADO --> RECONECTANDO : conexao Wi-Fi perdida
    CONECTADO --> CONECTADO : Blynk.run() (telemetria/comandos)
    RECONECTANDO --> INICIALIZANDO : aguarda 5 s e tenta de novo
```

| Estado          | Constante       | Comportamento                                                                  |
| --------------- | --------------- | ------------------------------------------------------------------------------ |
| INICIALIZANDO   | `NET_INIT`      | Dispara `beginWifiConnect()` e vai para CONECTANDO.                            |
| CONECTANDO      | `NET_CONNECTING`| Aguarda associação Wi-Fi; ao passar `WIFI_CONNECT_TIMEOUT_MS` (15 s), reconecta. |
| CONECTADO       | `NET_CONNECTED` | Chama `Blynk.run()`; se o Wi-Fi cair, vai para RECONECTANDO.                   |
| RECONECTANDO    | `NET_RECONNECTING` | Aguarda `WIFI_RETRY_MS` (5 s) e reinicia o ciclo de conexão.                |

---

## 7. Estrutura de dados — Datastreams Blynk

Todos os datastreams são **pinos virtuais (Virtual Pins)** definidos no firmware ([`main.ino`](main.ino)) e devem ser criados com o mesmo número no Template Blynk. Direção: **ESP32 → nuvem** (telemetria publicada por `Blynk.virtualWrite`) ou **nuvem → ESP32** (comandos recebidos por `BLYNK_WRITE`).

| Datastream         | Pino | Tipo            | Direção        | Descrição                                                       |
| ------------------ | ---- | --------------- | -------------- | --------------------------------------------------------------- |
| Temperatura °C     | V0   | Double          | ESP32 → nuvem  | Temperatura atual em Celsius                                    |
| Umidade            | V1   | Double          | ESP32 → nuvem  | Umidade relativa (%)                                            |
| Temperatura °F     | V2   | Double          | ESP32 → nuvem  | Temperatura atual em Fahrenheit                                 |
| Temp. mínima       | V3   | Double          | ESP32 → nuvem  | Mínimo de temperatura registrado                               |
| Temp. máxima       | V4   | Double          | ESP32 → nuvem  | Máximo de temperatura registrado                               |
| Umidade mínima     | V5   | Double          | ESP32 → nuvem  | Mínimo de umidade registrado                                   |
| Umidade máxima     | V6   | Double          | ESP32 → nuvem  | Máximo de umidade registrado                                   |
| RSSI               | V7   | Integer (dBm)   | ESP32 → nuvem  | Intensidade do sinal Wi-Fi                                      |
| Estado (texto)     | V8   | String          | ESP32 → nuvem  | Resumo: bloqueio, LED1, LED2, unidade e tela atual             |
| Tela do LCD        | V9   | Integer         | ESP32 → nuvem  | Índice da tela atual (0–4)                                     |
| LED 1              | V10  | Integer (0/1)   | bidirecional   | Comando do app e confirmação de estado do LED 1               |
| LED 2              | V11  | Integer (0/1)   | bidirecional   | Comando do app e confirmação de estado do LED 2               |
| RGB — R            | V12  | Integer (0–255) | nuvem → ESP32  | Componente vermelho do LED RGB                                 |
| RGB — G            | V13  | Integer (0–255) | nuvem → ESP32  | Componente verde do LED RGB                                    |
| RGB — B            | V14  | Integer (0–255) | nuvem → ESP32  | Componente azul do LED RGB                                     |
| Reset mín/máx      | V15  | Integer (0/1)   | nuvem → ESP32  | Botão que zera mínimos e máximos                              |
| Próxima tela       | V16  | Integer (0/1)   | nuvem → ESP32  | Botão que avança a tela do LCD                                |
| Unidade (°C/°F)    | V17  | Integer (0/1)   | ESP32 → nuvem  | Flag da unidade do gráfico (0=°C, 1=°F)                       |
| Bloqueio remoto    | V18  | Integer (0/1)   | ESP32 → nuvem  | Estado do Switch 1 (bloqueio da escrita remota dos LEDs)      |

> **Bidirecional (V10/V11):** o app envia o comando (`BLYNK_WRITE`) e o ESP32 reenvia o estado real (`virtualWrite`) para confirmar — inclusive quando o comando é ignorado por causa do bloqueio físico. No boot, `Blynk.syncAll()` faz a plataforma reenviar os últimos valores de todos os datastreams com `BLYNK_WRITE` (LEDs e RGB), sincronizando o estado.

---

## 8. Credenciais e sincronização de estado

### Credenciais fora do código (`secrets.h`)

O firmware **não contém segredos**. As três credenciais são lidas de `secrets.h`, incluído no topo do `.ino` e listado no `.gitignore`:

```cpp
#define BLYNK_AUTH_TOKEN     "..."  // Auth Token do dispositivo (Blynk)
#define SECRET_EAP_IDENTITY  "..."  // usuário eduroam (ex.: fulano@instituicao.edu.br)
#define SECRET_EAP_PASSWORD  "..."  // senha eduroam
```

Para configurar em uma nova máquina, copie o modelo e preencha:

```bash
cp secrets.h.example secrets.h
# edite secrets.h com o Auth Token e as credenciais eduroam
```

O Auth Token é usado em `Blynk.config(BLYNK_AUTH_TOKEN)`; identidade e senha são carregadas por `loadCreds()` e aplicadas em `connectEduroam()`.

### Sincronização de estado no boot

Ao estabelecer conexão com o servidor, `BLYNK_CONNECTED()` chama `Blynk.syncAll()`, que faz a nuvem reenviar os últimos valores salvos. Isso dispara os `BLYNK_WRITE()` de LED1/LED2/RGB, alinhando o estado físico ao estado exibido no dashboard. Em seguida, o ESP32 publica o estado textual e a tela atual.

---

## 9. Configuração do Blynk (template e token)

1. Crie uma conta em [blynk.cloud](https://blynk.cloud) e abra o **Blynk Web Console**.
2. **Developer Zone → Templates → Create New Template**:
   - *Name*: `ESP32` &nbsp;·&nbsp; *Hardware*: ESP32 &nbsp;·&nbsp; *Connection*: WiFi.
   - Anote o **Template ID** (no projeto: `TMPL2jCnnmG8U`). Ele e o nome já estão no topo do `main.ino`:
     ```cpp
     #define BLYNK_TEMPLATE_ID    "TMPL2jCnnmG8U"
     #define BLYNK_TEMPLATE_NAME  "ESP32"
     ```
3. Em **Datastreams**, crie um *Virtual Pin* para cada linha da [tabela da seção 7](#7-estrutura-de-dados--datastreams-blynk), respeitando número (V0…V18), tipo e faixa (0–255 para RGB, 0/1 para LEDs/botões).
4. Em **Web Dashboard / Mobile Dashboard**, adicione os widgets e associe cada um ao datastream correspondente (ver seção 11).
5. Em **Devices → New Device → From Template (ESP32)**, crie o dispositivo. Copie o **Auth Token** gerado e cole em `secrets.h` (`BLYNK_AUTH_TOKEN`). **Nunca** faça commit desse token.

---

## 10. Compilação e gravação do Firmware

> Requisitos: **Arduino IDE** (ou PlatformIO) com o **core ESP32** instalado.

1. Instale as bibliotecas: **Blynk** (`BlynkSimpleEsp32`), **DHT sensor library** (Adafruit) e **LiquidCrystal_I2C**.
2. Copie `secrets.h.example` para `secrets.h` e preencha o Auth Token e as credenciais do eduroam (ver seção 8).
3. Abra [`main.ino`](main.ino) na Arduino IDE.
4. Selecione a placa **ESP32 Dev Module** e a porta COM correta.
5. Confira as ligações conforme a seção [Hardware e pinagem](#3-hardware-e-pinagem). Para LED RGB de ânodo comum, ajuste `RGB_COMMON_ANODE` para `true`.
6. Compile e grave (Upload). Abra o **Monitor Serial a 115200 baud** para acompanhar a conexão Wi-Fi, o IP obtido e o estado da conexão com o Blynk.

> A simulação no [Wokwi](https://wokwi.com/projects/467110579728796673) reaproveita o mesmo esquema de ligações da protoboard.

---

## 11. Uso e dashboard

1. Energize o ESP32; o LCD mostra "Iniciando..." e depois alterna entre as telas. O Serial registra a conexão ao eduroam (IP) e ao servidor Blynk.
2. Abra o **app Blynk IoT** (ou o Web Console) com o dispositivo `ESP32`.
3. Acompanhe a telemetria: temperatura (°C/°F), umidade, mín/máx e RSSI nos widgets de exibição/gráfico.
4. Controle os atuadores: ligue/desligue **LED 1** e **LED 2** (botões/switches), ajuste o **LED RGB** (três sliders 0–255 em V12/V13/V14), use **Reset mín/máx** (V15) e **Próxima tela** (V16).
5. Com o **Switch 1 (bloqueio)** ativo no hardware, os comandos de LED do app são ignorados e o estado físico prevalece (o ESP32 reenvia o estado real ao app).

### Dashboard em funcionamento

![Dashboard Blynk do projeto ESP32](BLYNK_DASHBOARD.jpg)

*Web Console do Blynk com os widgets do dispositivo `ESP32`: switches dos LEDs, sliders RGB, gráficos de temperatura/umidade/RSSI, leituras atuais (°C, °F, umidade), mín/máx e os botões de comando (Próxima Tela, Reset Min/Max) e flags (Fahrenheit on/off, Block).*

### Widgets do dashboard

| Widget (rótulo no painel)        | Datastream(s) | Função                                  |
| -------------------------------- | ------------- | --------------------------------------- |
| `Grau C` / `Fahrenheit`          | V0, V2        | Temperatura atual em °C e °F            |
| `Umidade` (Value)                | V1            | Umidade atual                           |
| `Temperatura` (Chart)            | V0            | Gráfico de temperatura                  |
| `Umidade` (Chart)                | V1            | Gráfico de umidade                      |
| `Temp Max` / `Temp Min`          | V4, V3        | Máximo e mínimo de temperatura          |
| `Umid Max` / `Umid Min`          | V6, V5        | Máximo e mínimo de umidade              |
| `RSSI` (Chart)                   | V7            | Intensidade do sinal Wi-Fi             |
| `Led_1` / `Led_2` (Switch)       | V10, V11      | Liga/desliga LED 1 e LED 2              |
| `R` / `G` / `B` (Slider)         | V12, V13, V14 | Cor do LED RGB (0–255)                 |
| `Reset Min/Max` (Button)         | V15           | Zera mínimos e máximos                  |
| `Proxima Tela` (Button)          | V16           | Avança a tela do LCD                    |
| `Fahrenheit on/off` (Switch)     | V17           | Flag da unidade (°C/°F)                |
| `Block` (Switch)                 | V18           | Estado do bloqueio remoto dos LEDs      |

---

## 12. Limitações conhecidas

- **Plano gratuito do Blynk:** limita o número de *datastreams*, dispositivos e widgets por template, além de retenção curta do histórico (SuperChart). Este projeto usa 19 datastreams (V0–V18), próximo do teto do plano gratuito.
- **Wi-Fi WPA2-Enterprise (eduroam):** a conexão depende da infraestrutura da instituição; fora do campus o ESP32 não conecta. A máquina de estados continua tentando reconectar a cada 5 s e o resto do firmware (sensores, LCD, botões) segue funcionando — apenas a telemetria fica suspensa enquanto offline.
- **Histórico interno não publicado:** o vetor de médias por minuto (60 posições) é mantido em memória, mas nesta versão não é exposto como datastream — os gráficos usam a série em tempo real (V0/V1) na própria nuvem Blynk.
- **Latência:** a atualização do app depende da rede e do servidor Blynk; em redes congestionadas pode haver atraso de alguns segundos na telemetria/comandos.
- **Sem persistência local:** mín/máx e estado dos LEDs vivem em RAM; após reset, o estado é re-sincronizado pela nuvem (`syncAll`) quando há valores salvos.

---

## 13. Solução de problemas

| Sintoma                                  | Causa provável / Solução                                                                                              |
| ---------------------------------------- | -------------------------------------------------------------------------------------------------------------------- |
| `secrets.h: No such file`                | Você não copiou o modelo. Rode `cp secrets.h.example secrets.h` e preencha as credenciais.                            |
| Não conecta ao eduroam                   | Confira identidade/senha em `secrets.h` e a cobertura da rede. Veja o log Serial (timeout de 15 s).                   |
| Conecta ao Wi-Fi mas não ao Blynk        | Auth Token incorreto ou Template ID divergente. Confira `secrets.h` e os `#define BLYNK_TEMPLATE_*`.                  |
| Widgets sem dados                        | Datastream criado com número/tipo diferente do firmware. Confira a [tabela da seção 7](#7-estrutura-de-dados--datastreams-blynk). |
| Escrita nos LEDs ignorada                | Switch 1 (bloqueio remoto) ativo. Desative-o no hardware.                                                             |
| RGB não muda                             | Verifique a fiação e `RGB_COMMON_ANODE`; para ânodo comum, defina como `true`.                                       |
| Estado do app diverge do físico no boot  | Confirme que `BLYNK_CONNECTED()` chama `Blynk.syncAll()` e que os datastreams de LED/RGB existem no template.         |
| Token aparece no Git                     | Verifique se `secrets.h` está no `.gitignore`. Se já foi commitado, gere um novo Auth Token e reescreva o histórico.  |
