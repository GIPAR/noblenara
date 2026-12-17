/**
 * @file noblenara_config.h
 * @brief Configuration file for Noblenara Wheelchair Project
 * @details ROS2 Jazzy + micro-ROS on ESP32-WROOM-32
 *
 * Hardware:
 * - ESP32-WROOM-32 DevKit
 * - 2x ZKP3808 Encoders (600 PPR, quadrature = 2400 counts/rev)
 * - MPU6050 IMU
 * - 2x BTS7960 H-Bridge Motor Controllers
 * - Ottobock B400 Wheelchair Base
 */

#ifndef NOBLENARA_CONFIG_H
#define NOBLENARA_CONFIG_H

//=============================================================================
// DIMENSÕES DO ROBÔ - [METROS]
//=============================================================================
#define WHEEL_DIAMETER 0.350
#define WHEEL_RADIUS (WHEEL_DIAMETER / 2.0)
#define WHEEL_LR_DISTANCE 0.51

#define WHEEL_CIRCUMFERENCE (3.14159265359 * WHEEL_DIAMETER)
#define METERS_PER_COUNT (WHEEL_CIRCUMFERENCE / COUNTS_PER_REV)

//=============================================================================
// CONFIGURAÇÕES DO ENCONDER
//=============================================================================
#define ENCODER_LEFT_A 33
#define ENCODER_LEFT_B 32
#define ENCODER_RIGHT_A 34
#define ENCODER_RIGHT_B 35

#define COUNTS_PER_REV 2400
#define ENCODER_PPR 600

//=============================================================================
// CONFIGURAÇÕES DO MOTOR
//=============================================================================
#define PWM_MAX 100
#define PWM_MIN -PWM_MAX

#define MOTOR_LEFT_LPWM 26
#define MOTOR_LEFT_RPWM 25
#define MOTOR_EN 23
#define MOTOR_RIGHT_LPWM 27
#define MOTOR_RIGHT_RPWM 14

// Ganhos PI IMC 330 validados em bancada (16/12/2026)
#define lK_P 2.6189213f       // P Left  (%/m/s)
#define lK_I 100.5004378f     // I Left  (%/m)
#define lK_D 0.0f             // D Left
#define lDEADBAND_FF 9.7810764f   // Compensacao aditiva de zona morta Left (%)

#define rK_P 2.8982206f       // P Right (%/m/s)
#define rK_I 93.0403012f      // I Right (%/m)
#define rK_D 0.0f             // D Right
#define rDEADBAND_FF 11.6136104f  // Compensacao aditiva de zona morta Right (%)

//=============================================================================
// GERENCIAMENTO DE MOVIMENTO (CURVA-S E POUSO SUAVE)
//=============================================================================
#define lPLANT_GAIN 0.0268878f    // Ganho estatico Hammerstein Left ((m/s)/%PWM)
#define lPLANT_TAU_S 0.0260588f   // Constante de tempo Left (s)
#define rPLANT_GAIN 0.0289749f    // Ganho estatico Hammerstein Right ((m/s)/%PWM)
#define rPLANT_TAU_S 0.0311502f   // Constante de tempo Right (s)
#define VELOCITY_FF_ALPHA 0.90f   // Fracao de feedforward 2-DOF da referencia

#define LINEAR_ACCEL_MAX_MPS2 2.40f
#define LINEAR_DECEL_MAX_MPS2 5.60f
#define LINEAR_JERK_MAX_MPS3 22.00f
#define LINEAR_DECEL_JERK_MAX_MPS3 85.00f
#define ANGULAR_ACCEL_MAX_RADPS2 4.50f
#define ANGULAR_DECEL_MAX_RADPS2 10.50f
#define ANGULAR_JERK_MAX_RADPS3 30.00f
#define ANGULAR_DECEL_JERK_MAX_RADPS3 130.00f

#define WATCHDOG_DECEL_MAX_MPS2 6.50f
#define WATCHDOG_JERK_MAX_MPS3 110.00f
#define WATCHDOG_ANGULAR_DECEL_MAX_RADPS2 12.00f
#define WATCHDOG_ANGULAR_JERK_MAX_RADPS3 150.00f

#define MAX_CMD_LINEAR_MPS 2.00f
#define MAX_CMD_ANGULAR_RADPS 2.50f
#define TARGET_ZERO_EPS_MPS 0.005f
#define MEASURED_STOP_EPS_MPS 0.025f
#define DEADBAND_TAPER_MPS 0.050f
#define STOP_SETTLE_STREAK 2
#define STOP_SETTLE_TIMEOUT_S 0.25f
#define REVERSE_PLUG_ERR_MPS 0.20f
#define HW_LOOP_TIMEOUT_US 150000

//=============================================================================
// CONFIGURAÇÕES DA BATERIA
//=============================================================================
#define VOLTAGE_RATIO (4.85 * (4.85 / 3.3))
#define VOLTAGE1_PIN 13
#define VOLTAGE2_PIN 12

//=============================================================================
// CONFIGURAÇÕES MICRO-ROS
//=============================================================================
// #define MICRO_ROS_AGENT_IP    "192.168.1.100"
#define MICRO_ROS_AGENT_PORT 8888

// Taxas de Publicação (ms)
#define WATCHDOG_PUBLISH_RATE 20
#define BATTERY_PUBLISH_RATE 1000
// Telemetria apos o acionamento dos motores. 20 ms = nominalmente 50 Hz.
#define WHEEL_TELEMETRY_PUBLISH_RATE 20

// ROS2 Topic Names
#define ODOM_TOPIC "/noblenara/odom"
#define IMU_TOPIC "/noblenara/imu/data"
#define CMD_VEL_TOPIC "/noblenara/cmd_vel"
#define BATTERY_TOPIC "/noblenara/battery_status"
#define WHEEL_TELEMETRY_TOPIC "/noblenara/wheel_telemetry"

// ROS2 Service Names
#define SetPID_SERVICE "/noblenara/set_pid"

// Timeout do Robô
#define CMD_TIMEOUT_MS 500

#endif
