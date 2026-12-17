# Controle PI Discreto (IMC 330), Curva-S e Segurança na ESP32

Este documento descreve as alterações implementadas no firmware da ESP32 (`nara-main/Circuito/ESP32`) para o controle de velocidade das rodas motrizes da cadeira NARA, substituindo os ganhos empíricos anteriores e os pisos fixos de PWM por uma malha PI discreta sintonizada via IMC (*Internal Model Control*), com compensação de zona morta, *feedforward* 2-DOF, perfilador de movimento em Curva-S de 3ª ordem e supervisão independente de hardware.

---

## 1. Arquivos Alterados e Adicionados

| Arquivo | Tipo | Finalidade |
|---|---|---|
| [`nara-main/Circuito/ESP32/include/noblenara_config.h`](../../nara-main/Circuito/ESP32/include/noblenara_config.h) | Modificado | Ganhos PI IMC 330 por roda, compensação de zona morta, parâmetros do modelo Hammerstein, limites assimétricos de Curva-S, pouso suave e timeout do supervisor de hardware |
| [`nara-main/Circuito/ESP32/include/noblenara_motion.h`](../../nara-main/Circuito/ESP32/include/noblenara_motion.h) | Novo | Implementação C++11 sem alocação dinâmica de `nara_motion::ScurveAxis`, `nara_motion::CoordinatedTwistProfiler` e `nara_motion::WheelPiController` |
| [`nara-main/Circuito/ESP32/src/main.cpp`](../../nara-main/Circuito/ESP32/src/main.cpp) | Modificado | Integração da Curva-S e do controlador PI 2-DOF, guarda contra `NaN`/`Inf` em `/noblenara/cmd_vel`, inicialização segura dos pinos MCPWM/`MOTOR_EN`, supervisor via `esp_timer` e telemetria detalhada em `/noblenara/wheel_telemetry` |
| [`nara-main/Circuito/ESP32/tests/check_scurve_stop.cpp`](../../nara-main/Circuito/ESP32/tests/check_scurve_stop.cpp) | Novo | Suíte de testes em host (`g++`) para verificar *fuzz* da Curva-S, ausência de recuo reverso na parada, limites de salto de PWM, rastreamento IMC 330 e parada coordenada em curva |

---

## 2. Controlador PI Discreto (IMC 330) e Feedforward 2-DOF

### 2.1 Parâmetros de Controle por Roda

| Parâmetro | Anterior (`development`) | Roda Esquerda (Atual) | Roda Direita (Atual) | Unidade / Descrição |
|---|---:|---:|---:|---|
| `K_P` (`lK_P` / `rK_P`) | `25.0` | `2.6189213f` | `2.8982206f` | Ganho proporcional (`%/m/s`) |
| `K_I` (`lK_I` / `rK_I`) | `30.0` | `100.5004378f` | `93.0403012f` | Ganho integral contínuo equivalente (`%/m`) |
| `K_D` (`lK_D` / `rK_D`) | `0.0` | `0.0f` | `0.0f` | Ganho derivativo (desabilitado) |
| `DEADBAND_FF` (`lDEADBAND_FF` / `rDEADBAND_FF`) | Piso fixo `20.0%` / `22.5%` | `9.7810764f` | `11.6136104f` | Compensação aditiva de zona morta (`% PWM`) |
| `PLANT_GAIN` (`lPLANT_GAIN` / `rPLANT_GAIN`) | — | `0.0268878f` | `0.0289749f` | Ganho estático Hammerstein (`(m/s)/%PWM`) |
| `PLANT_TAU_S` (`lPLANT_TAU_S` / `rPLANT_TAU_S`) | — | `0.0260588f` | `0.0311502f` | Constante de tempo mecânica (`s`) |
| `VELOCITY_FF_ALPHA` | — | `0.90f` | `0.90f` | Fração do *feedforward* 2-DOF da referência |

O controlador é instanciado em `nara-main/Circuito/ESP32/src/main.cpp` via `nara_motion::WheelPiController pidLeft(...)` e `pidRight(...)`. Caso novos ganhos sejam enviados em tempo de execução pelo serviço `/noblenara/set_pid`, `setTunings()` atualiza `kp`, `ki` e `kd` sem reiniciar o estado da malha.

### 2.2 Por que o Ganho Derivativo (`K_D`) é `0.0f`

Optou-se por manter a malha estritamente **PI (`lK_D = rK_D = 0.0f`)** por três motivos físicos:

1. **Amplificação da quantização do encoder:** com roda de diâmetro `WHEEL_DIAMETER = 0.350 m`, resolução `COUNTS_PER_REV = 2400` (`600 PPR` em quadratura) e período de malha próximo de `24 ms`, a variação de 1 pulso equivale a aproximadamente `0.0191 m/s`. A ação derivativa discreta multiplica esse degrau por `1 / dt` ($\approx 41{,}7\text{ s}^{-1}$), injetando ruído de chaveamento nas pontes-H BTS7960 sem ganho real de amortecimento.
2. **Dinâmica de 1ª ordem sobreamortecida:** os conjuntos motor-roda comportam-se como sistemas de 1ª ordem com zona morta e atraso de transporte, sem par de polos subamortecidos que exija antecipação derivativa.
3. **Atraso de transporte dominante:** como o atraso puro das rodas (~`40 ms`) supera a constante de tempo mecânica (`26–31 ms`), o termo `D` apenas amplifica ruído de alta frequência na região em que o atraso degrada a fase.

### 2.3 Estratégias Embarcadas em `WheelPiController`

Dentro de `nara_motion::WheelPiController::step(...)` (`noblenara_motion.h`):

- **Saturação de intervalo de integração (`dt_int`):** limitado a `[0.010, 0.050] s` para evitar saltos numéricos caso o ciclo sofra atraso serial momentâneo.
- **Compensação de zona morta com *taper* na parada:**
  - Durante partida ou cruzeiro, aplica-se a pré-carga aditiva completa `±DEADBAND_FF` no sentido da referência.
  - Quando o alvo aproxima-se de zero (`stopping_to_zero` ou `target * raw_target < 0`), a compensação é atenuada linearmente por `std::min(1.0, |target| / DEADBAND_TAPER_MPS)` (`DEADBAND_TAPER_MPS = 0.050f`), evitando oscilações ao pousar.
- **Feedforward 2-DOF:** soma `ff_alpha * (target + plant_tau_s * target_accel) / plant_gain` à ação PI, reduzindo atraso de seguimento e exigindo menor esforço do integrador.
- **Reinício em reversão de sentido:** se `prev_target * target < 0.0`, o acumulador integral é zerado imediatamente para evitar trancos.
- **Descarregamento suave do integrador na frenagem:** ao desacelerar em direção a zero, o integrador pro-movimento é escalonado proporcionalmente por `target / prev_target`, removendo o excesso acumulado antes de atingir o repouso.
- **Anti-windup condicional:** se `|candidate| > PWM_MAX` (`100%`) e o erro tem o mesmo sinal do comando, o incremento integral `di` é zerado.
- **Proteção contra *plugging* reverso (`REVERSE_PLUG_ERR_MPS = 0.20f`):** durante parada normal para zero (`raw_target == 0`), impede inversão brusca de sinal na ponte-H enquanto o erro de frenagem estiver dentro da faixa segura, evitando recuo indesejado ao parar.
- **Pouso suave e detecção de repouso (`parked`):** quando comando bruto e perfilado estão abaixo de `TARGET_ZERO_EPS_MPS` (`0.005 m/s`), considera a cadeira parada após `STOP_SETTLE_STREAK = 2` ciclos com `|speed| < MEASURED_STOP_EPS_MPS` (`0.025 m/s`) ou após `STOP_SETTLE_TIMEOUT_S = 0.25 s`, ativando `zero_override = true` (PWM `0%` com frenagem dinâmica estática pelos dois lados em `LOW` e `MOTOR_EN = HIGH`).

---

## 3. Gerenciamento de Movimento em Curva-S (`CoordinatedTwistProfiler`)

Para evitar que comandos em degrau do teleoperador ou do Nav2 gerem trancos mecânicos na partida e na parada, `CoordinatedTwistProfiler` filtra `(cmd_v, cmd_w)` em duas instâncias de `ScurveAxis` (linear e angular) antes da cinemática diferencial:

- **Perfil UDDU em forma fechada:** calcula em tempo constante a transição de 3ª ordem com aceleração e *jerk* limitados sem alocação dinâmica em *heap*.
- **Limites assimétricos:** a desaceleração e o *jerk* de parada são mais rápidos que os de partida para responder prontamente ao soltar o comando, mantendo suavidade nas partidas.
- **Parada coordenada em curva:** quando velocidade linear e angular reduzem simultaneamente no mesmo sentido, `minDuration()` sincroniza os tempos de parada ajustando o eixo mais rápido para preservar a curvatura da trajetória até o repouso.

### Limites Configurados em `noblenara_config.h`

| Constante | Valor | Descrição |
|---|---:|---|
| `MAX_CMD_LINEAR_MPS` | `2.00f` | Saturação de comando linear em `/noblenara/cmd_vel` (`m/s`) |
| `MAX_CMD_ANGULAR_RADPS` | `2.50f` | Saturação de comando angular em `/noblenara/cmd_vel` (`rad/s`) |
| `LINEAR_ACCEL_MAX_MPS2` | `2.40f` | Aceleração linear máxima em avanço/partida (`m/s²`) |
| `LINEAR_DECEL_MAX_MPS2` | `5.60f` | Desaceleração linear máxima em frenagem normal (`m/s²`) |
| `LINEAR_JERK_MAX_MPS3` | `22.00f` | *Jerk* linear máximo em aceleração (`m/s³`) |
| `LINEAR_DECEL_JERK_MAX_MPS3` | `85.00f` | *Jerk* linear máximo em frenagem (`m/s³`) |
| `ANGULAR_ACCEL_MAX_RADPS2` | `4.50f` | Aceleração angular máxima em partida (`rad/s²`) |
| `ANGULAR_DECEL_MAX_RADPS2` | `10.50f` | Desaceleração angular máxima em frenagem (`rad/s²`) |
| `ANGULAR_JERK_MAX_RADPS3` | `30.00f` | *Jerk* angular máximo em partida (`rad/s³`) |
| `ANGULAR_DECEL_JERK_MAX_RADPS3` | `130.00f` | *Jerk* angular máximo em frenagem (`rad/s³`) |
| `WATCHDOG_DECEL_MAX_MPS2` | `6.50f` | Desaceleração linear em timeout do watchdog (`m/s²`) |
| `WATCHDOG_JERK_MAX_MPS3` | `110.00f` | *Jerk* linear em timeout do watchdog (`m/s³`) |
| `WATCHDOG_ANGULAR_DECEL_MAX_RADPS2` | `12.00f` | Desaceleração angular em timeout do watchdog (`rad/s²`) |
| `WATCHDOG_ANGULAR_JERK_MAX_RADPS3` | `150.00f` | *Jerk* angular em timeout do watchdog (`rad/s³`) |

---

## 4. Segurança de Hardware, Watchdog e micro-ROS

As seguintes proteções estão ativas em `nara-main/Circuito/ESP32/src/main.cpp`:

1. **Inicialização inibida dos drivers:** no início de `setup()`, os pinos `MOTOR_EN` (`23`), `MOTOR_LEFT_LPWM` (`26`), `MOTOR_LEFT_RPWM` (`25`), `MOTOR_RIGHT_LPWM` (`27`) e `MOTOR_RIGHT_RPWM` (`14`) são imediatamente configurados em `OUTPUT` e nível `LOW`, e os módulos MCPWM (`20 kHz`) são inicializados em `0%` antes da associação aos GPIOs. `MOTOR_EN` só vai para `HIGH` após a inicialização do agente micro-ROS.
2. **Supervisor independente por hardware (`esp_timer`):** um temporizador periódico (`hw_supervise_callback`, a cada `10 ms`) verifica `esp_timer_get_time() - last_control_tick_us`. Caso o loop principal trave por mais de `HW_LOOP_TIMEOUT_US` (`150000 us` = `150 ms`), o pino `MOTOR_EN` é desligado diretamente em seção crítica.
3. **Watchdog de comunicação (`CMD_TIMEOUT_MS = 500 ms`):** na perda de mensagens em `/noblenara/cmd_vel`, `motionProfiler.step(0.0, 0.0, dt, true)` executa Curva-S rápida de desaceleração até zero sem travamento brusco dos motores.
4. **Sanitização de entrada:** mensagens não finitas (`NaN` ou `Inf`) em `/noblenara/cmd_vel` zeram imediatamente os alvos.

### Interface ROS 2 / micro-ROS (`ROS_DOMAIN_ID = 77`, Serial `921600 baud`)

- **Assinatura:** `/noblenara/cmd_vel` (`geometry_msgs/msg/Twist`, QoS `sensor_data`, `depth = 1`)
- **Publicações:**
  - `/noblenara/odom` (`nav_msgs/msg/Odometry`)
  - `/noblenara/imu/data` (`sensor_msgs/msg/Imu`)
  - `/noblenara/battery_status` (`sensor_msgs/msg/BatteryState`, a cada `1000 ms`)
  - `/noblenara/wheel_telemetry` (`noblenara_interface/msg/WheelTelemetry`, taxa nominal de `50 Hz` / `20 ms`, QoS `best_effort`, contendo alvos, medições, parcelas `P`/`I`/`D`, acumulador integral, ganhos ativos e sinalizadores de *feedforward*, saturação e *zero override*)
- **Serviço:** `/noblenara/set_pid` (`noblenara_interface/srv/SetPID`)

---

## 5. Compilação, Testes Unitários e Upload

### Teste unitário da Curva-S e do controlador PI (em host Linux)

```bash
cd nara-main/Circuito/ESP32
g++ -std=c++11 -Wall -Wextra -Werror -O2 tests/check_scurve_stop.cpp -lm -o /tmp/check_scurve_stop
/tmp/check_scurve_stop
```

Cobre `10.000` cenários aleatórios da Curva-S, parada sem sobressinal nem recuo reverso (`0.70 -> 0 m/s`), limites de salto de PWM, erro estacionário `< 0.5%` com ganhos IMC 330 e sincronização angular-linear em curva.

### Compilação e gravação na ESP32 (PlatformIO)

```bash
cd nara-main/Circuito/ESP32
pio run
pio run -t upload
```

---

## 6. Dados Experimentais Coletados

Todos os **123 arquivos `.csv`** coletados nas etapas de identificação da planta (`15/12/2026`), validação experimental do PI IMC 330 (`16/12/2026`) e ensaios de frenagem em Curva-S com IMU (`17/12/2026`) estão organizados em [`nara-main/Circuito/dados para construção do pid/`](../../nara-main/Circuito/dados%20para%20constru%C3%A7%C3%A3o%20do%20pid/README.md).

