#include <Arduino.h>
#include <micro_ros_platformio.h>
#include "noblenara_config.h"
#include <noblenara_interface/srv/set_pid.h>
#include <noblenara_interface/msg/wheel_telemetry.h>

#include <rcl/rcl.h>
#include <rclc/rclc.h>
#include <rclc/executor.h>

#include <QuickPID.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include <Wire.h>
#include <ESP32Encoder.h>
#include <driver/mcpwm.h>
#include "soc/mcpwm_periph.h"

#include <sensor_msgs/msg/imu.h>
#include <nav_msgs/msg/odometry.h> 
#include <geometry_msgs/msg/twist.h>
#include <sensor_msgs/msg/battery_state.h>

// MicroROS
rclc_support_t support;
rcl_allocator_t allocator;
rcl_init_options_t init_options;
rcl_node_t node;
rclc_executor_t executor;
size_t ros_domain;

rcl_subscription_t cmd_vel_sub;
geometry_msgs__msg__Twist cmd_vel_msg;
rcl_publisher_t encoder_pub;
nav_msgs__msg__Odometry encoder_msg;
rcl_publisher_t imu_pub;
sensor_msgs__msg__Imu imu_msg;
rcl_timer_t timer_watchdog;

rcl_publisher_t battery_pub;
sensor_msgs__msg__BatteryState battery_msg;
rcl_timer_t timer_battery;

rcl_publisher_t wheel_telemetry_pub;
noblenara_interface__msg__WheelTelemetry wheel_telemetry_msg;

rcl_service_t pid_service;
const rosidl_service_type_support_t * type_support = ROSIDL_GET_SRV_TYPE_SUPPORT(noblenara_interface, srv, SetPID);
noblenara_interface__srv__SetPID_Request pid_request_msg;
noblenara_interface__srv__SetPID_Response pid_response_msg;

// MPU6050
Adafruit_MPU6050 mpu;

// ENCODER
ESP32Encoder encoderLeft;
ESP32Encoder encoderRight;

//Variáveis
int64_t CountLeft = 0;            //Variáveis para armazenar contagens atuais
int64_t CountRight = 0;
double newLeft = 0;               //Variáveis para armazenar distancia
double newRight = 0;
double newCenter = 0;

double posX = 0.0;                // Variáveis para odometria
double posY = 0.0;
double theta = 0.0;

bool imu_ok = false;
unsigned long last_imu_retry_ms = 0;
bool wheel_telemetry_ready = false; // Variáveis da WheelTelemetry
bool command_received = false;
bool watchdog_active = false;
uint32_t control_sequence = 0;
uint32_t previous_cycle_duration_us = 0;
uint32_t telemetry_publish_failures = 0;
unsigned long last_telemetry_publish_ms = 0;
unsigned long command_age_ms = 0;

double linearVel = 0.0;           // Variáveis de velocidade
double angularVel = 0.0;
double targetlinearVel = 0.0;
double targetangularVel = 0.0;
double targetleftVel = 0.0;
double targetrightVel = 0.0;

unsigned long timestamp = 0;              // Timestamp para cálculo de velocidade
unsigned long timehelper = 0;
float dt = 0;
unsigned long watchdog_cmdvel = 0;

// Variáveis e Objetos do PID com TIMER Mode
float input_left, output_left, setpoint_left;
float input_right, output_right, setpoint_right;

QuickPID pidLeft(&input_left, &output_left, &setpoint_left, 
                 lK_P, lK_I, lK_D, 
                 QuickPID::Action::direct);
                 
QuickPID pidRight(&input_right, &output_right, &setpoint_right,
                 rK_P, rK_I, rK_D,
                 QuickPID::Action::direct);

float lkp_live, lkd_live, lki_live; // Variáveis para Mudança de PID Dinâmicas
float rkp_live, rkd_live, rki_live;

void callback_watchdog(rcl_timer_t * timer, int64_t last_call_time);
void callback_encoder();
void callback_imu();
void callback_battery(rcl_timer_t * timer, int64_t last_call_time);
void service_callback(const void * request_msg, void * response_msg);
void callback_cmd_vel(const void * msgin);
void callback_motorcontrol();
void callback_wheel_telemetry(uint32_t elapsed_before_telemetry_us);


//=============================================================================
//                        FUNÇÕES DE CONTROLE DE VELOCIDADE

void callback_cmd_vel(const void * msgin){
  watchdog_cmdvel = millis();
  command_received = true;

  geometry_msgs__msg__Twist * msg = (geometry_msgs__msg__Twist *) msgin;
  targetlinearVel = msg->linear.x;
  targetangularVel = msg->angular.z;

  targetleftVel = targetlinearVel - (targetangularVel * WHEEL_LR_DISTANCE / 2.0);
  targetrightVel = targetlinearVel + (targetangularVel * WHEEL_LR_DISTANCE / 2.0);
}

void callback_motorcontrol(){
    input_left  = newLeft  / dt;
    input_right = newRight / dt;
    setpoint_left  = targetleftVel;
    setpoint_right = targetrightVel;

    pidLeft.Compute();   
    pidRight.Compute();

    // ====================================================================
    // ZONA MORTA DINÂMICA INDEPENDENTE (Compensação de Assimetria)
    
    float DEADBAND_LEFT = 20;  
    float DEADBAND_RIGHT = 22.5; 

    float final_pwm_left = output_left;
    float final_pwm_right = output_right;
    wheel_telemetry_msg.minimum_pwm_applied[0] = false;
    wheel_telemetry_msg.minimum_pwm_applied[1] = false;

    // Compensação da Roda Esquerda
    if (setpoint_left > 0.05 && output_left < DEADBAND_LEFT && output_left > 0) {
        final_pwm_left = DEADBAND_LEFT;
        wheel_telemetry_msg.minimum_pwm_applied[0] = true;
    } else if (setpoint_left < -0.05 && output_left > -DEADBAND_LEFT && output_left < 0) {
        final_pwm_left = -DEADBAND_LEFT;
        wheel_telemetry_msg.minimum_pwm_applied[0] = true;
    }

    // Compensação da Roda Direita (O motor problemático)
    if (setpoint_right > 0.05 && output_right < DEADBAND_RIGHT && output_right > 0) {
        final_pwm_right = DEADBAND_RIGHT;
        wheel_telemetry_msg.minimum_pwm_applied[1] = true;
    } else if (setpoint_right < -0.05 && output_right > -DEADBAND_RIGHT && output_right < 0) {
        final_pwm_right = -DEADBAND_RIGHT;
        wheel_telemetry_msg.minimum_pwm_applied[1] = true;
    }
    
    // Desliga totalmente se o alvo for zero (Segurança)
    if (fabs(setpoint_left) < 0.01) final_pwm_left = 0.0;
    if (fabs(setpoint_right) < 0.01) final_pwm_right = 0.0;
    wheel_telemetry_msg.zero_target_override[0] = fabs(setpoint_left) < 0.01;
    wheel_telemetry_msg.zero_target_override[1] = fabs(setpoint_right) < 0.01;
    // ====================================================================

    // Motor direito (Usando o PWM compensado)
    if(final_pwm_right >= 0){
      mcpwm_set_signal_low(MCPWM_UNIT_1, MCPWM_TIMER_0, MCPWM_GEN_A);
      mcpwm_set_duty(MCPWM_UNIT_1, MCPWM_TIMER_0, MCPWM_GEN_B, final_pwm_right);
      mcpwm_set_duty_type(MCPWM_UNIT_1, MCPWM_TIMER_0, MCPWM_GEN_B, MCPWM_DUTY_MODE_0);
    } else {
      mcpwm_set_signal_low(MCPWM_UNIT_1, MCPWM_TIMER_0, MCPWM_GEN_B);
      mcpwm_set_duty(MCPWM_UNIT_1, MCPWM_TIMER_0, MCPWM_GEN_A, fabs(final_pwm_right));
      mcpwm_set_duty_type(MCPWM_UNIT_1, MCPWM_TIMER_0, MCPWM_GEN_A, MCPWM_DUTY_MODE_0);
    }

    // Motor esquerdo (Usando o PWM compensado)
    if(final_pwm_left >= 0){
      mcpwm_set_signal_low(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_GEN_A);
      mcpwm_set_duty(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_GEN_B, final_pwm_left);
      mcpwm_set_duty_type(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_GEN_B, MCPWM_DUTY_MODE_0);
    } else {
      mcpwm_set_signal_low(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_GEN_B);
      mcpwm_set_duty(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_GEN_A, fabs(final_pwm_left));
      mcpwm_set_duty_type(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_GEN_A, MCPWM_DUTY_MODE_0);
    }

    // Snapshot apos aplicar o PWM, sem publicar nem alocar memoria aqui.
    wheel_telemetry_msg.target_mps[0] = setpoint_left;
    wheel_telemetry_msg.target_mps[1] = setpoint_right;
    wheel_telemetry_msg.measured_mps[0] = input_left;
    wheel_telemetry_msg.measured_mps[1] = input_right;
    wheel_telemetry_msg.error_mps[0] = setpoint_left - input_left;
    wheel_telemetry_msg.error_mps[1] = setpoint_right - input_right;
    wheel_telemetry_msg.pid_output_pct[0] = output_left;
    wheel_telemetry_msg.pid_output_pct[1] = output_right;
    wheel_telemetry_msg.applied_pwm_pct[0] = final_pwm_left;
    wheel_telemetry_msg.applied_pwm_pct[1] = final_pwm_right;
    wheel_telemetry_msg.p_term_pct[0] = pidLeft.GetPterm();
    wheel_telemetry_msg.p_term_pct[1] = pidRight.GetPterm();
    wheel_telemetry_msg.i_term_pct[0] = pidLeft.GetIterm();
    wheel_telemetry_msg.i_term_pct[1] = pidRight.GetIterm();
    wheel_telemetry_msg.d_term_pct[0] = pidLeft.GetDterm();
    wheel_telemetry_msg.d_term_pct[1] = pidRight.GetDterm();
    wheel_telemetry_msg.output_sum_pct[0] = pidLeft.GetOutputSum();
    wheel_telemetry_msg.output_sum_pct[1] = pidRight.GetOutputSum();
    wheel_telemetry_msg.kp[0] = pidLeft.GetKp();
    wheel_telemetry_msg.kp[1] = pidRight.GetKp();
    wheel_telemetry_msg.ki[0] = pidLeft.GetKi();
    wheel_telemetry_msg.ki[1] = pidRight.GetKi();
    wheel_telemetry_msg.kd[0] = pidLeft.GetKd();
    wheel_telemetry_msg.kd[1] = pidRight.GetKd();
    wheel_telemetry_msg.pid_at_output_limit[0] = fabs(output_left) >= PWM_MAX;
    wheel_telemetry_msg.pid_at_output_limit[1] = fabs(output_right) >= PWM_MAX;
}


//=============================================================================
//                        FUNÇÕES DE CÁLCULO

void callback_encoder(){
  CountLeft  = encoderLeft.getCount();
  CountRight = encoderRight.getCount();

  unsigned long now = millis();
  dt = (float)(now - timehelper) / 1000.0f;
  if (dt <= 0.0f) dt = 0.001f;  // guarda contra divisão por zero
  
  timehelper = now; // ATUALIZA O TEMPO AQUI, DEPOIS DE CALCULAR O DT!
  encoderLeft.clearCount();   
  encoderRight.clearCount();

  // DELTA de distância neste ciclo
  newLeft   = CountLeft  * METERS_PER_COUNT;
  newRight  = CountRight * METERS_PER_COUNT;
  newCenter = (newLeft + newRight) / 2.0;

  // Velocidades reais para o PID (m/s)
  linearVel  = newCenter / dt;
  angularVel = ((newRight - newLeft) / WHEEL_LR_DISTANCE) / dt;
  float velLeft = newLeft / dt;
  float velRight = newRight / dt;

  // Acúmulo de posição para o EKF/SLAM
  theta = theta + ((newRight - newLeft) / WHEEL_LR_DISTANCE);
  posX = posX + (newCenter * cos(theta));
  posY = posY + (newCenter * sin(theta));

  // Preencher mensagem
  int64_t ns = rmw_uros_epoch_nanos();
  encoder_msg.header.stamp.sec = (int32_t)(ns / 1000000000LL);
  encoder_msg.header.stamp.nanosec = (uint32_t)(ns % 1000000000LL);
  
  encoder_msg.pose.pose.position.x = posX;
  encoder_msg.pose.pose.position.y = posY;
  encoder_msg.pose.pose.position.z = 0.0;
  
  // Quaternion simplificado (só rotação em Z)
  encoder_msg.pose.pose.orientation.x = 0.0;
  encoder_msg.pose.pose.orientation.y = 0.0;
  encoder_msg.pose.pose.orientation.z = sin(theta / 2.0);
  encoder_msg.pose.pose.orientation.w = cos(theta / 2.0);
  
  encoder_msg.twist.twist.linear.x = linearVel;
  encoder_msg.twist.twist.linear.y = 0.0;
  encoder_msg.twist.twist.linear.z = 0.0;
  //encoder_msg.twist.twist.linear.y = velLeft;
  //encoder_msg.twist.twist.linear.z = velRight;
  
  encoder_msg.twist.twist.angular.x = 0.0;
  encoder_msg.twist.twist.angular.y = 0.0;
  encoder_msg.twist.twist.angular.z = angularVel;

  rcl_ret_t ret = rcl_publish(&encoder_pub, &encoder_msg, NULL);

  if (ret != RCL_RET_OK) {
    // Falha ao publicar odometria — mantém motores no estado atual
  }
}

bool init_imu(){
  if (!mpu.begin()) return false;
  mpu.setAccelerometerRange(MPU6050_RANGE_8_G);
  mpu.setGyroRange(MPU6050_RANGE_500_DEG);
  mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
  return true;
}

void callback_imu(){
  if (!imu_ok) return;
  sensors_event_t a, g, temp;
  mpu.getEvent(&a, &g, &temp);

  // Preencher timestamp
  int64_t ns = rmw_uros_epoch_nanos();
  imu_msg.header.stamp.sec = (int32_t)(ns / 1000000000LL);
  imu_msg.header.stamp.nanosec = (uint32_t)(ns % 1000000000LL);

  // Acelerômetro (m/s²)
  imu_msg.linear_acceleration.x = a.acceleration.x;
  imu_msg.linear_acceleration.y = a.acceleration.y;
  imu_msg.linear_acceleration.z = a.acceleration.z;

  // Giroscópio (rad/s)
  imu_msg.angular_velocity.x = g.gyro.x;
  imu_msg.angular_velocity.y = g.gyro.y;
  imu_msg.angular_velocity.z = g.gyro.z;

  // Publicar
  rcl_ret_t ret = rcl_publish(&imu_pub, &imu_msg, NULL);

  if (ret != RCL_RET_OK) {

  }
}


//=============================================================================
//                        FUNÇÕES AUXILIARES
void callback_battery(rcl_timer_t * timer, int64_t last_call_time){
  if (timer == NULL) return;
  if (!imu_ok && millis() - last_imu_retry_ms >= 2000) { last_imu_retry_ms = millis(); imu_ok = init_imu(); }

  float raw1 = analogRead(VOLTAGE1_PIN);
  float voltage1 = raw1 * (3.3f / 4095.1f) * VOLTAGE_RATIO;

  float raw2 = analogRead(VOLTAGE2_PIN);
  float voltage2 = raw2 * (3.3f / 4095.1f) * VOLTAGE_RATIO;

  battery_msg.cell_voltage.data[0] = voltage1;
  battery_msg.cell_voltage.data[1] = voltage2;
  battery_msg.cell_voltage.size = 2;
  battery_msg.voltage = voltage1 + voltage2;

  int64_t ns = rmw_uros_epoch_nanos();
  battery_msg.header.stamp.sec = (int32_t)(ns / 1000000000LL);
  battery_msg.header.stamp.nanosec = (uint32_t)(ns % 1000000000LL);

  rcl_ret_t ret = rcl_publish(&battery_pub, &battery_msg, NULL);

  if (ret != RCL_RET_OK) {

  }
}

void service_callback(const void * request_msg, void * response_msg){
  // Cast messages to expected types
  noblenara_interface__srv__SetPID_Request * req_in = (noblenara_interface__srv__SetPID_Request *) request_msg;
  noblenara_interface__srv__SetPID_Response * res_in = (noblenara_interface__srv__SetPID_Response *) response_msg;

  if(req_in->select_motor == 0){
    lkp_live = req_in->kp;
    lkd_live = req_in->kd;
    lki_live = req_in->ki;
    rkp_live = req_in->kp;
    rkd_live = req_in->kd;
    rki_live = req_in->ki;
  }
  else if(req_in->select_motor == 1){
    lkp_live = req_in->kp;
    lkd_live = req_in->kd;
    lki_live = req_in->ki;
  }
  else if(req_in->select_motor == 2){
    rkp_live = req_in->kp;
    rkd_live = req_in->kd;
    rki_live = req_in->ki;
  }

  pidLeft.SetTunings(lkp_live, lki_live, lkd_live);
  pidRight.SetTunings(rkp_live, rki_live, rkd_live);

  snprintf(res_in->result.data, res_in->result.capacity, "OK!");
  res_in->result.size = strlen(res_in->result.data);
}


//=============================================================================
//                          FUNÇÃO PRINCIPAL

void callback_watchdog(rcl_timer_t * timer, int64_t last_call_time){
  if (timer == NULL) return;

  const uint32_t cycle_start_us = micros();
  command_age_ms = millis() - watchdog_cmdvel;
  watchdog_active = command_age_ms >= CMD_TIMEOUT_MS;
  if (watchdog_active){
    targetleftVel  = 0.0;
    targetrightVel = 0.0;
    pidLeft.Reset();
    pidRight.Reset();
    mcpwm_set_signal_low(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_GEN_A);
    mcpwm_set_signal_low(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_GEN_B);
    mcpwm_set_signal_low(MCPWM_UNIT_1, MCPWM_TIMER_0, MCPWM_GEN_A);
    mcpwm_set_signal_low(MCPWM_UNIT_1, MCPWM_TIMER_0, MCPWM_GEN_B);
  }

  callback_encoder();
  callback_imu();
  callback_motorcontrol();
  ++control_sequence;
  callback_wheel_telemetry(micros() - cycle_start_us);
  previous_cycle_duration_us = micros() - cycle_start_us;
}

void callback_wheel_telemetry(uint32_t elapsed_before_telemetry_us){
  if (!wheel_telemetry_ready) return;
  const unsigned long now = millis();
  if (now - last_telemetry_publish_ms < WHEEL_TELEMETRY_PUBLISH_RATE) return;
  last_telemetry_publish_ms = now;

  wheel_telemetry_msg.stamp = encoder_msg.header.stamp;
  wheel_telemetry_msg.sequence = control_sequence;
  wheel_telemetry_msg.uptime_ms = timehelper;
  wheel_telemetry_msg.command_age_ms = command_age_ms;
  wheel_telemetry_msg.command_received = command_received;
  wheel_telemetry_msg.watchdog_active = watchdog_active;
  wheel_telemetry_msg.time_synchronized = rmw_uros_epoch_synchronized();
  wheel_telemetry_msg.control_dt_s = dt;
  wheel_telemetry_msg.previous_cycle_duration_us = previous_cycle_duration_us;
  wheel_telemetry_msg.cycle_duration_before_telemetry_us = elapsed_before_telemetry_us;
  wheel_telemetry_msg.telemetry_publish_failures = telemetry_publish_failures;
  wheel_telemetry_msg.command_linear_mps = targetlinearVel;
  wheel_telemetry_msg.command_angular_radps = targetangularVel;

  // Best effort: a telemetria nao espera confirmacao DDS do agente.
  if (rcl_publish(&wheel_telemetry_pub, &wheel_telemetry_msg, NULL) != RCL_RET_OK) {
    ++telemetry_publish_failures;
  }
}


//==============================================================
//                              SETUP

void setup() {
  Serial.begin(921600); // 921600 Para permitir corretamente todos os dados para serem passados rapidamente

  // CONFIGURAÇÕES
  set_microros_serial_transports(Serial);
  delay(500);

  // ENCODER
  ESP32Encoder::useInternalWeakPullResistors = UP;
  encoderLeft.attachFullQuad(ENCODER_LEFT_B, ENCODER_LEFT_A);
  encoderRight.attachFullQuad(ENCODER_RIGHT_A, ENCODER_RIGHT_B);

  encoderLeft.clearCount();
  encoderRight.clearCount();

  // IMU - Inicializar MPU6050
  imu_ok = init_imu();

  // MCPWM (Modulo PWN Física da ESP32)
  mcpwm_gpio_init(MCPWM_UNIT_0, MCPWM0A, MOTOR_LEFT_RPWM);
  mcpwm_gpio_init(MCPWM_UNIT_0, MCPWM0B, MOTOR_LEFT_LPWM);
  mcpwm_gpio_init(MCPWM_UNIT_1, MCPWM0A, MOTOR_RIGHT_RPWM);
  mcpwm_gpio_init(MCPWM_UNIT_1, MCPWM0B, MOTOR_RIGHT_LPWM);

  mcpwm_config_t pwm_config;
  pwm_config.frequency = 20000;
  pwm_config.cmpr_a = 0;
  pwm_config.cmpr_b = 0;
  pwm_config.counter_mode = MCPWM_UP_COUNTER;
  pwm_config.duty_mode = MCPWM_DUTY_MODE_0;

  mcpwm_init(MCPWM_UNIT_0, MCPWM_TIMER_0, &pwm_config);
  mcpwm_init(MCPWM_UNIT_1, MCPWM_TIMER_0, &pwm_config);

  pinMode(MOTOR_EN, OUTPUT);
  digitalWrite(MOTOR_EN, HIGH);
  
  // PID COnfiguration -> Set: TIMER mode (Chamado por TIMER externo)
  pidLeft.SetMode(QuickPID::Control::timer);
  pidLeft.SetOutputLimits(-100.0, 100.0);  // Porcentagem
  pidLeft.SetSampleTimeUs(20000);          // 20ms = 50Hz
  
  pidRight.SetMode(QuickPID::Control::timer);
  pidRight.SetOutputLimits(-100.0, 100.0);
  pidRight.SetSampleTimeUs(20000);

  lkp_live = lK_P;
  lkd_live = lK_D;
  lki_live = lK_I;

  rkp_live = rK_P;
  rkd_live = rK_D;
  rki_live = rK_I;

  // Battery Control Config
  pinMode(VOLTAGE1_PIN, INPUT);
  pinMode(VOLTAGE2_PIN, INPUT);

  // Inicialização das Variáveis do Tempo
  timehelper = millis();
  watchdog_cmdvel = millis();

  // Setup microROS
  allocator = rcl_get_default_allocator();
  ros_domain = 77;

  rmw_qos_profile_t cmd_vel_qos = rmw_qos_profile_sensor_data;
  cmd_vel_qos.depth = 1;

  init_options = rcl_get_zero_initialized_init_options();
  rcl_init_options_init(&init_options, allocator);
  rcl_init_options_set_domain_id(&init_options, ros_domain);
  
  rmw_uros_sync_session(1000);
  if (!rmw_uros_epoch_synchronized()) {
    // Em caso de falhas —
  }
  
  rclc_support_init_with_options(&support, 0, NULL, &init_options, &allocator);
  rclc_node_init_default(&node, "esp32_imu", "", &support);

  const int MAX_SYNC_ATTEMPTS = 10;
  bool time_synced = false;
 
  for (int attempt = 1; attempt <= MAX_SYNC_ATTEMPTS && !time_synced; attempt++) {
    rmw_uros_sync_session(1000);   // timeout de 1s por tentativa
    time_synced = rmw_uros_epoch_synchronized();
 
    if (!time_synced) {
      delay(500);   // espera meio segundo antes de tentar de novo
    }
  }
 
  sensor_msgs__msg__BatteryState__init(&battery_msg);
  nav_msgs__msg__Odometry__init(&encoder_msg);
  sensor_msgs__msg__Imu__init(&imu_msg);
  noblenara_interface__srv__SetPID_Request__init(&pid_request_msg);
  noblenara_interface__srv__SetPID_Response__init(&pid_response_msg);
  noblenara_interface__msg__WheelTelemetry__init(&wheel_telemetry_msg);

  // Setup das Mensagens - Precisa inicializar na ordem correta
  static char service_buffer[20]; // Ensure this is large enough for your longest message
  pid_response_msg.result.data = service_buffer;
  pid_response_msg.result.capacity = sizeof(service_buffer);
  pid_response_msg.result.size = 0;

  encoder_msg.header.frame_id.data = (char *)"odom";
  encoder_msg.header.frame_id.size = strlen("odom");
  encoder_msg.header.frame_id.capacity = encoder_msg.header.frame_id.size + 1;

  encoder_msg.child_frame_id.data = (char *)"robot_footprint";
  encoder_msg.child_frame_id.size = strlen("robot_footprint");
  encoder_msg.child_frame_id.capacity = encoder_msg.child_frame_id.size + 1;

  imu_msg.header.frame_id.data = (char *)"imu_link";
  imu_msg.header.frame_id.size = strlen("imu_link");
  imu_msg.header.frame_id.capacity = strlen("imu_link") + 1;

  imu_msg.orientation_covariance[0] = -1.0;

  battery_msg.present = true;
  battery_msg.power_supply_status = sensor_msgs__msg__BatteryState__POWER_SUPPLY_STATUS_DISCHARGING;
  battery_msg.power_supply_health = sensor_msgs__msg__BatteryState__POWER_SUPPLY_HEALTH_GOOD;
  battery_msg.power_supply_technology = sensor_msgs__msg__BatteryState__POWER_SUPPLY_TECHNOLOGY_VRLA;

  static float cell_data[2];                                  // O microROS não aloca memória para arrays e sequências, portanto é necessário alocá-las
  battery_msg.cell_voltage.data = cell_data;
  battery_msg.cell_voltage.capacity = 2;
  battery_msg.cell_voltage.size = 0;

  rclc_publisher_init_default(
    &encoder_pub,
    &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(nav_msgs, msg, Odometry),
    ODOM_TOPIC
  );

  rclc_publisher_init_default(
    &imu_pub,
    &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(sensor_msgs, msg, Imu),
    IMU_TOPIC
  );

  rclc_publisher_init_default(
    &battery_pub,
    &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(sensor_msgs, msg, BatteryState),
    BATTERY_TOPIC
  );

  rclc_subscription_init(
    &cmd_vel_sub,
    &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(geometry_msgs, msg, Twist),
    CMD_VEL_TOPIC,
    &cmd_vel_qos
  );

  rclc_service_init_default( &pid_service, &node, type_support, SetPID_SERVICE);

  rcl_ret_t ret = rclc_publisher_init_default(
    &wheel_telemetry_pub,
    &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(
        noblenara_interface, msg, WheelTelemetry
    ),
    WHEEL_TELEMETRY_TOPIC
);

wheel_telemetry_ready = (ret == RCL_RET_OK);

  // Timer e Executor
  rclc_timer_init_default2(&timer_watchdog, &support, RCL_MS_TO_NS(WATCHDOG_PUBLISH_RATE), callback_watchdog, true);
  rclc_timer_init_default2(&timer_battery, &support, RCL_MS_TO_NS(BATTERY_PUBLISH_RATE), callback_battery, true);
  rclc_executor_init(&executor, &support.context, 4, &allocator);
  rclc_executor_add_timer(&executor, &timer_watchdog);
  rclc_executor_add_timer(&executor, &timer_battery);
  rclc_executor_add_subscription(&executor, &cmd_vel_sub, &cmd_vel_msg, &callback_cmd_vel, ON_NEW_DATA);
  rclc_executor_add_service(&executor, &pid_service, &pid_request_msg, &pid_response_msg, service_callback);
}

void loop() {
  rclc_executor_spin_some(&executor, RCL_MS_TO_NS(100));
}
