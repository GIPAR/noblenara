#ifndef NOBLENARA_MOTION_H
#define NOBLENARA_MOTION_H

#include <cmath>
#include <cstdint>
#include "noblenara_config.h"

namespace nara_motion {

/**
 * @brief Closed-form 1D third-order jerk-limited S-curve velocity axis.
 *
 * Solves the time-optimal 3-segment (UDDU) transition from (v, a) to (vf, 0)
 * under asymmetric acceleration bounds [-a_neg, +a_pos] and jerk |j| <= j_max.
 * Pure C++11, zero heap allocations.
 */
class ScurveAxis {
public:
  double v;
  double a;

  ScurveAxis() : v(0.0), a(0.0) {}

  void reset(double v_init = 0.0) {
    v = std::isfinite(v_init) ? v_init : 0.0;
    a = 0.0;
  }

  double minDuration(double vf, double a_pos, double a_neg, double j_max) const {
    if (!std::isfinite(vf) || j_max <= 1e-6 || a_pos <= 1e-6 || a_neg <= 1e-6) {
      return 0.0;
    }
    double v_cur = v;
    double a_cur = a;
    double rec_t = 0.0;

    if (a_cur > a_pos) {
      const double t_rec = (a_cur - a_pos) / j_max;
      v_cur += a_cur * t_rec - 0.5 * j_max * t_rec * t_rec;
      a_cur = a_pos;
      rec_t = t_rec;
    } else if (a_cur < -a_neg) {
      const double t_rec = (-a_neg - a_cur) / j_max;
      v_cur += a_cur * t_rec + 0.5 * j_max * t_rec * t_rec;
      a_cur = -a_neg;
      rec_t = t_rec;
    }

    const double vd = vf - v_cur;
    if (std::fabs(vd) < 1e-6 && std::fabs(a_cur) < 1e-5) {
      return rec_t;
    }

    double best_t0 = 0.0, best_t1 = 0.0, best_t2 = 0.0, best_j0 = 0.0;
    double best_total = -1.0;
    if (solveSegments(v_cur, a_cur, vf, a_pos, a_neg, j_max,
                      best_t0, best_t1, best_t2, best_j0, best_total)) {
      return rec_t + best_total;
    }
    return rec_t + std::fabs(a_cur) / j_max;
  }

  void step(double vf, double dt_s, double a_pos, double a_neg, double j_max) {
    if (!std::isfinite(dt_s) || dt_s <= 0.0) {
      return;
    }
    const double dt = std::fmax(0.001, std::fmin(0.100, dt_s));
    if (!std::isfinite(vf)) {
      vf = 0.0;
    }
    if (a_pos <= 1e-6 || a_neg <= 1e-6 || j_max <= 1e-6) {
      v = vf;
      a = 0.0;
      return;
    }

    if (std::fabs(vf - v) < 1e-6 && std::fabs(a) < 1e-5) {
      v = vf;
      a = 0.0;
      return;
    }

    double rem = dt;
    if (a > a_pos) {
      const double t_rec = (a - a_pos) / j_max;
      const double h = std::fmin(rem, t_rec);
      v += a * h - 0.5 * j_max * h * h;
      a -= j_max * h;
      rem -= h;
      if (rem <= 1e-9) {
        return;
      }
    } else if (a < -a_neg) {
      const double t_rec = (-a_neg - a) / j_max;
      const double h = std::fmin(rem, t_rec);
      v += a * h + 0.5 * j_max * h * h;
      a += j_max * h;
      rem -= h;
      if (rem <= 1e-9) {
        return;
      }
    }

    if (std::fabs(vf - v) < 1e-6 && std::fabs(a) < 1e-5) {
      v = vf;
      a = 0.0;
      return;
    }

    double t0 = 0.0, t1 = 0.0, t2 = 0.0, j0 = 0.0, total_t = 0.0;
    if (!solveSegments(v, a, vf, a_pos, a_neg, j_max, t0, t1, t2, j0, total_t)) {
      // Numerical fallback: drive acceleration toward zero within j_max
      if (a > 0.0) {
        const double h = std::fmin(rem, a / j_max);
        v += a * h - 0.5 * j_max * h * h;
        a -= j_max * h;
      } else if (a < 0.0) {
        const double h = std::fmin(rem, -a / j_max);
        v += a * h + 0.5 * j_max * h * h;
        a += j_max * h;
      } else {
        v = vf;
      }
      return;
    }

    if (rem >= total_t) {
      v = vf;
      a = 0.0;
      return;
    }

    const double seg_t[3] = {t0, t1, t2};
    const double seg_j[3] = {j0, 0.0, -j0};
    for (int i = 0; i < 3; ++i) {
      if (rem <= 0.0) {
        break;
      }
      const double h = std::fmin(rem, seg_t[i]);
      if (h > 0.0) {
        v += a * h + 0.5 * seg_j[i] * h * h;
        a += seg_j[i] * h;
        rem -= h;
      }
    }
  }

private:
  static bool solveSegments(double v0, double a0, double vf,
                            double a_pos, double a_neg, double j_max,
                            double &out_t0, double &out_t1, double &out_t2,
                            double &out_j0, double &out_total) {
    const double vd = vf - v0;
    bool found = false;
    double best_total = 0.0;

    const double signs[2] = {1.0, -1.0};
    const double alims[2] = {a_pos, -a_neg};

    for (int idx = 0; idx < 2; ++idx) {
      const double sgn = signs[idx];
      const double a_lim = alims[idx];
      const double j = sgn * j_max;

      // Case 1: Triangular acceleration (t1 == 0)
      const double h2 = 0.5 * a0 * a0 + j * vd;
      if (h2 >= -1e-12) {
        const double h = std::sqrt(std::fmax(0.0, h2));
        const double a_peak = sgn * h;
        double t0 = (a_peak - a0) / j;
        double t2 = a_peak / j;
        if (t0 >= -1e-9 && t2 >= -1e-9 &&
            std::fabs(a_peak) <= std::fabs(a_lim) + 1e-7) {
          t0 = std::fmax(0.0, t0);
          t2 = std::fmax(0.0, t2);
          const double tot = t0 + t2;
          if (!found || tot < best_total) {
            found = true;
            best_total = tot;
            out_t0 = t0;
            out_t1 = 0.0;
            out_t2 = t2;
            out_j0 = j;
            out_total = tot;
          }
        }
      }

      // Case 2: Trapezoidal acceleration (reaches a_lim)
      double t0 = (a_lim - a0) / j;
      double t2 = a_lim / j;
      if (t0 >= -1e-9 && t2 >= -1e-9) {
        t0 = std::fmax(0.0, t0);
        t2 = std::fmax(0.0, t2);
        const double dv02 = 0.5 * (a0 + a_lim) * t0 + 0.5 * a_lim * t2;
        double t1 = (vd - dv02) / a_lim;
        if (t1 >= -1e-9) {
          t1 = std::fmax(0.0, t1);
          const double tot = t0 + t1 + t2;
          if (!found || tot < best_total) {
            found = true;
            best_total = tot;
            out_t0 = t0;
            out_t1 = t1;
            out_t2 = t2;
            out_j0 = j;
            out_total = tot;
          }
        }
      }
    }

    return found;
  }
};

struct TwistProfileSample {
  double linear_vel;
  double linear_acc;
  double angular_vel;
  double angular_acc;
  double left_vel;
  double right_vel;
  double left_acc;
  double right_acc;

  TwistProfileSample()
      : linear_vel(0.0), linear_acc(0.0),
        angular_vel(0.0), angular_acc(0.0),
        left_vel(0.0), right_vel(0.0),
        left_acc(0.0), right_acc(0.0) {}
};

class CoordinatedTwistProfiler {
public:
  ScurveAxis lin;
  ScurveAxis ang;

  CoordinatedTwistProfiler(
      double wheel_base_m = WHEEL_LR_DISTANCE,
      double lin_acc = LINEAR_ACCEL_MAX_MPS2,
      double lin_dec = LINEAR_DECEL_MAX_MPS2,
      double lin_jrk = LINEAR_JERK_MAX_MPS3,
      double lin_dec_jrk = LINEAR_DECEL_JERK_MAX_MPS3,
      double ang_acc = ANGULAR_ACCEL_MAX_RADPS2,
      double ang_dec = ANGULAR_DECEL_MAX_RADPS2,
      double ang_jrk = ANGULAR_JERK_MAX_RADPS3,
      double ang_dec_jrk = ANGULAR_DECEL_JERK_MAX_RADPS3,
      double wd_lin_dec = WATCHDOG_DECEL_MAX_MPS2,
      double wd_lin_jrk = WATCHDOG_JERK_MAX_MPS3,
      double wd_ang_dec = WATCHDOG_ANGULAR_DECEL_MAX_RADPS2,
      double wd_ang_jrk = WATCHDOG_ANGULAR_JERK_MAX_RADPS3)
      : wheel_base(wheel_base_m),
        lin_accel(lin_acc), lin_decel(lin_dec), lin_jerk(lin_jrk),
        lin_decel_jerk(lin_dec_jrk),
        ang_accel(ang_acc), ang_decel(ang_dec), ang_jerk(ang_jrk),
        ang_decel_jerk(ang_dec_jrk),
        wd_lin_decel(wd_lin_dec), wd_lin_jerk(wd_lin_jrk),
        wd_ang_decel(wd_ang_dec), wd_ang_jerk(wd_ang_jrk) {}

  void reset() {
    lin.reset(0.0);
    ang.reset(0.0);
  }

  TwistProfileSample step(double cmd_v, double cmd_w, double dt_s, bool fast_stop = false) {
    if (!std::isfinite(cmd_v)) cmd_v = 0.0;
    if (!std::isfinite(cmd_w)) cmd_w = 0.0;

    double lin_apos = 0.0, lin_aneg = 0.0, lin_j = 0.0;
    double ang_apos = 0.0, ang_aneg = 0.0, ang_j = 0.0;

    if (fast_stop) {
      lin_apos = wd_lin_decel;
      lin_aneg = wd_lin_decel;
      lin_j = wd_lin_jerk;
      ang_apos = wd_ang_decel;
      ang_aneg = wd_ang_decel;
      ang_j = wd_ang_jerk;
    } else {
      lin_apos = (lin.v >= -0.01) ? lin_accel : lin_decel;
      lin_aneg = (lin.v <= 0.01) ? lin_accel : lin_decel;
      const bool lin_slowing_or_rev =
          (std::fabs(cmd_v) < std::fabs(lin.v) - 1e-3) || (cmd_v * lin.v < -1e-6);
      lin_j = lin_slowing_or_rev ? lin_decel_jerk : lin_jerk;
      ang_apos = (ang.v >= -0.01) ? ang_accel : ang_decel;
      ang_aneg = (ang.v <= 0.01) ? ang_accel : ang_decel;
      const bool ang_slowing_or_rev =
          (std::fabs(cmd_w) < std::fabs(ang.v) - 1e-3) || (cmd_w * ang.v < -1e-6);
      ang_j = ang_slowing_or_rev ? ang_decel_jerk : ang_jerk;
    }

    // Coordinated turn-stopping: keep curvature ratio when both axes slow down
    const bool lin_slowing = (std::fabs(cmd_v) < std::fabs(lin.v) - 1e-3) &&
                             (cmd_v * lin.v >= -1e-6);
    const bool ang_slowing = (std::fabs(cmd_w) < std::fabs(ang.v) - 1e-3) &&
                             (cmd_w * ang.v >= -1e-6);
    if (lin_slowing && ang_slowing) {
      const double t_lin = lin.minDuration(cmd_v, lin_apos, lin_aneg, lin_j);
      const double t_ang = ang.minDuration(cmd_w, ang_apos, ang_aneg, ang_j);
      if (t_lin > t_ang && t_ang > 0.02) {
        const double ratio = std::fmax(0.15, t_ang / t_lin);
        const double j_ratio = std::fmax(0.05, ratio * ratio);
        ang_apos *= ratio;
        ang_aneg *= ratio;
        ang_j *= j_ratio;
      } else if (t_ang > t_lin && t_lin > 0.02) {
        const double ratio = std::fmax(0.15, t_lin / t_ang);
        const double j_ratio = std::fmax(0.05, ratio * ratio);
        lin_apos *= ratio;
        lin_aneg *= ratio;
        lin_j *= j_ratio;
      }
    }

    lin.step(cmd_v, dt_s, lin_apos, lin_aneg, lin_j);
    ang.step(cmd_w, dt_s, ang_apos, ang_aneg, ang_j);

    TwistProfileSample out;
    out.linear_vel = lin.v;
    out.linear_acc = lin.a;
    out.angular_vel = ang.v;
    out.angular_acc = ang.a;
    out.left_vel = lin.v - 0.5 * wheel_base * ang.v;
    out.right_vel = lin.v + 0.5 * wheel_base * ang.v;
    out.left_acc = lin.a - 0.5 * wheel_base * ang.a;
    out.right_acc = lin.a + 0.5 * wheel_base * ang.a;
    return out;
  }

private:
  double wheel_base;
  double lin_accel, lin_decel, lin_jerk, lin_decel_jerk;
  double ang_accel, ang_decel, ang_jerk, ang_decel_jerk;
  double wd_lin_decel, wd_lin_jerk;
  double wd_ang_decel, wd_ang_jerk;
};

struct WheelPiSample {
  double proportional;
  double increment;
  double derivative;
  double integral;
  double feedforward;
  double pwm;
  bool ff_applied;
  bool zero_override;
  bool saturated;

  WheelPiSample()
      : proportional(0.0), increment(0.0), derivative(0.0),
        integral(0.0), feedforward(0.0), pwm(0.0),
        ff_applied(false), zero_override(true), saturated(false) {}
};

class WheelPiController {
public:
  WheelPiController(double kp_init, double ki_init, double kd_init, double ff_init,
                    double plant_gain_init = 0.0, double plant_tau_init = 0.0,
                    double ff_alpha_init = 0.0)
      : kp(kp_init), ki(ki_init), kd(kd_init), ff_offset(ff_init),
        plant_gain(plant_gain_init), plant_tau_s(plant_tau_init), ff_alpha(ff_alpha_init),
        integral(0.0), prev_target(0.0), prev_speed(0.0), has_prev(false),
        parked(true), rest_streak(0), rest_elapsed_s(0.0), last_motion_dir(0) {}

  void reset() {
    integral = 0.0;
    prev_target = 0.0;
    prev_speed = 0.0;
    has_prev = false;
    parked = true;
    rest_streak = 0;
    rest_elapsed_s = 0.0;
    last_motion_dir = 0;
  }

  void setTunings(double new_kp, double new_ki, double new_kd) {
    if (std::isfinite(new_kp) && new_kp >= 0.0) kp = new_kp;
    if (std::isfinite(new_ki) && new_ki >= 0.0) ki = new_ki;
    if (std::isfinite(new_kd) && new_kd >= 0.0) kd = new_kd;
  }

  double getKp() const { return kp; }
  double getKi() const { return ki; }
  double getKd() const { return kd; }

  WheelPiSample step(double target, double speed, double dt_s,
                     double raw_target, double target_accel = 0.0) {
    WheelPiSample out;
    if (!std::isfinite(target) || !std::isfinite(speed) || !std::isfinite(dt_s) ||
        !std::isfinite(raw_target) || !std::isfinite(target_accel) || dt_s <= 0.0) {
      reset();
      out.zero_override = true;
      return out;
    }

    const double dt_int = std::fmax(0.010, std::fmin(0.050, dt_s));
    const bool stopping_to_zero = (std::fabs(raw_target) < double(TARGET_ZERO_EPS_MPS));
    const bool approaching_zero = stopping_to_zero || (target * raw_target < 0.0);
    const bool want_rest = stopping_to_zero &&
                           (std::fabs(target) < double(TARGET_ZERO_EPS_MPS));

    if (want_rest) {
      rest_elapsed_s += dt_int;
      if (std::fabs(speed) < double(MEASURED_STOP_EPS_MPS)) {
        ++rest_streak;
      } else {
        rest_streak = 0;
      }
      if (parked || rest_streak >= STOP_SETTLE_STREAK ||
          rest_elapsed_s >= double(STOP_SETTLE_TIMEOUT_S)) {
        reset();
        out.zero_override = true;
        return out;
      }
    } else {
      parked = false;
      rest_streak = 0;
      rest_elapsed_s = 0.0;
      if (raw_target >= double(TARGET_ZERO_EPS_MPS) ||
          target >= double(TARGET_ZERO_EPS_MPS)) {
        last_motion_dir = 1;
      } else if (raw_target <= -double(TARGET_ZERO_EPS_MPS) ||
                 target <= -double(TARGET_ZERO_EPS_MPS)) {
        last_motion_dir = -1;
      }
    }

    // Zera o acumulador ao inverter o sentido da roda para evitar tranco/windup.
    if (prev_target * target < 0.0) {
      integral = 0.0;
    }

    // Descarregamento suave do integrador pro-movimento ao desacelerar para zero
    if (approaching_zero && has_prev && std::fabs(prev_target) > 1e-4 &&
        std::fabs(target) < std::fabs(prev_target)) {
      if (prev_target * integral > 0.0) {
        const double ratio = std::fmax(0.0, target / prev_target);
        integral *= ratio;
      }
    }

    const double error = target - speed;
    const double p = kp * error;
    const double d = (has_prev && kd > 0.0) ? (-kd * (speed - prev_speed) / dt_int) : 0.0;

    // Pre-carga imediata na partida; taper linear da zona morta apenas na parada
    double ff_dz = 0.0;
    if (approaching_zero) {
      const double taper = std::fmin(1.0, std::fabs(target) / double(DEADBAND_TAPER_MPS));
      ff_dz = (std::fabs(target) > 1e-5) ? std::copysign(ff_offset * taper, target) : 0.0;
    } else {
      const double dir_ref = (std::fabs(target) > 1e-5) ? target : raw_target;
      ff_dz = std::copysign(ff_offset, dir_ref);
    }

    // Feedforward 2-DOF opcional baseado no modelo Hammerstein identificado
    const double ff_model = (plant_gain > 1e-6 && ff_alpha > 0.0)
        ? (ff_alpha * (target + plant_tau_s * target_accel) / plant_gain)
        : 0.0;
    const double ff = ff_dz + ff_model;

    double di = ki * dt_int * error;
    const double candidate = p + integral + di + d + ff;
    if (!std::isfinite(candidate)) {
      reset();
      out.zero_override = true;
      return out;
    }

    // Anti-windup condicional: trava integracao se saturado no sentido do erro.
    if (std::fabs(candidate) > double(PWM_MAX) && candidate * error >= 0.0) {
      di = 0.0;
    }

    // Evita inversao brusca de ponte-H (plugging reverso) durante parada normal para zero
    bool clamp_pos_only = false;
    bool clamp_neg_only = false;
    if (stopping_to_zero) {
      if ((last_motion_dir > 0 || target > 0.0 || speed > 0.01) && candidate < 0.0 &&
          error > -double(REVERSE_PLUG_ERR_MPS)) {
        if (di < 0.0) {
          di = 0.0;
        }
        clamp_pos_only = true;
      } else if ((last_motion_dir < 0 || target < 0.0 || speed < -0.01) && candidate > 0.0 &&
                 error < double(REVERSE_PLUG_ERR_MPS)) {
        if (di > 0.0) {
          di = 0.0;
        }
        clamp_neg_only = true;
      }
    }

    integral += di;

    double u = p + integral + d + ff;
    if (clamp_pos_only) {
      u = std::fmax(0.0, u);
    } else if (clamp_neg_only) {
      u = std::fmin(0.0, u);
    }
    const double clamped = std::fmax(-double(PWM_MAX), std::fmin(double(PWM_MAX), u));

    prev_target = target;
    prev_speed = speed;
    has_prev = true;

    out.proportional = p;
    out.increment = di;
    out.derivative = d;
    out.integral = integral;
    out.feedforward = ff;
    out.pwm = clamped;
    out.ff_applied = (std::fabs(ff_dz) > 1e-3);
    out.zero_override = false;
    out.saturated = (std::fabs(u) >= double(PWM_MAX));
    return out;
  }

  // Compatibility overload (4 args) for existing 1-DOF callers
  WheelPiSample step(double target, double speed, double dt_s) {
    return step(target, speed, dt_s, target, 0.0);
  }

private:
  double kp, ki, kd, ff_offset;
  double plant_gain, plant_tau_s, ff_alpha;
  double integral;
  double prev_target;
  double prev_speed;
  bool has_prev;
  bool parked;
  int rest_streak;
  double rest_elapsed_s;
  int last_motion_dir;
};

}  // namespace nara_motion

#endif  // NOBLENARA_MOTION_H
