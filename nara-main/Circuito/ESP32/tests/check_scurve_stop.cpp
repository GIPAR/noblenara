#include "../include/noblenara_motion.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>

namespace {

constexpr double DT = 0.024;
constexpr double DIST = 3.14159265358979323846 * 0.350 / 2400.0;

struct PlantSpec {
  double gain;
  double tau;
  double delay;
  double kp;
  double ki;
  double deadband;
};

constexpr PlantSpec PLANT_E = {
    lPLANT_GAIN, lPLANT_TAU_S, 0.04006391590068523,
    lK_P, lK_I, lDEADBAND_FF};
constexpr PlantSpec PLANT_D = {
    rPLANT_GAIN, rPLANT_TAU_S, 0.04094281054766155,
    rK_P, rK_I, rDEADBAND_FF};

class DeterministicRng {
public:
  explicit DeterministicRng(uint64_t seed) : state(seed) {}

  uint64_t nextU64() {
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return state * 0x2545F4914F6CDD1DULL;
  }

  double uniform(double lo, double hi) {
    const double u = static_cast<double>(nextU64() >> 11) * (1.0 / 9007199254740992.0);
    return lo + (hi - lo) * u;
  }

private:
  uint64_t state;
};

struct SimStopResult {
  double t_first_move_s;
  double t_rise90_s;
  double t_stop_s;
  double dist_m;
  double max_dpwm_pct;
  double min_speed;
  double max_speed;
  double min_pwm;
  double max_pwm;
  bool zero_latched;
};

SimStopResult simulateStop(const PlantSpec &p, double v_cruise,
                           double creep_mps = 0.0, bool fast_stop = false,
                           double controller_gain_nom = -1.0,
                           double controller_tau_nom = -1.0,
                           double controller_ff_nom = -1.0) {
  const double c_gain = (controller_gain_nom > 0.0) ? controller_gain_nom : p.gain;
  const double c_tau = (controller_tau_nom > 0.0) ? controller_tau_nom : p.tau;
  const double c_ff = (controller_ff_nom > 0.0) ? controller_ff_nom : p.deadband;

  nara_motion::ScurveAxis axis;
  nara_motion::WheelPiController pi(
      p.kp, p.ki, 0.0, c_ff, c_gain, c_tau, VELOCITY_FF_ALPHA);

  const double pole = std::exp(-DT / p.tau);
  const double frac = p.delay / DT - 1.0;

  double pos = 0.0;
  double prev_cnt = 0.0;
  double speed = 0.0;
  double prev_u = 0.0;
  double old_u = 0.0;
  double prev_pwm = 0.0;

  SimStopResult res{};
  res.t_first_move_s = -1.0;
  res.t_rise90_s = -1.0;
  res.t_stop_s = -1.0;
  res.dist_m = 0.0;
  res.max_dpwm_pct = 0.0;
  res.min_speed = 1e9;
  res.max_speed = -1e9;
  res.min_pwm = 1e9;
  res.max_pwm = -1e9;
  res.zero_latched = false;

  double pos_at_stop = 0.0;
  const double t_cmd_stop = 2.5;
  const int total_steps = 260;

  for (int k = 0; k < total_steps; ++k) {
    const double t = k * DT;
    const double raw_cmd = (t < t_cmd_stop) ? v_cruise : 0.0;

    if (t >= t_cmd_stop && pos_at_stop == 0.0) {
      pos_at_stop = pos;
    }

    double a_pos = fast_stop ? WATCHDOG_DECEL_MAX_MPS2
                             : ((axis.v >= -0.01) ? LINEAR_ACCEL_MAX_MPS2 : LINEAR_DECEL_MAX_MPS2);
    double a_neg = fast_stop ? WATCHDOG_DECEL_MAX_MPS2
                             : ((axis.v <= 0.01) ? LINEAR_ACCEL_MAX_MPS2 : LINEAR_DECEL_MAX_MPS2);
    const bool slowing_or_rev =
        (std::fabs(raw_cmd) < std::fabs(axis.v) - 1e-3) || (raw_cmd * axis.v < -1e-6);
    double j_max = fast_stop ? WATCHDOG_JERK_MAX_MPS3
                             : (slowing_or_rev ? LINEAR_DECEL_JERK_MAX_MPS3 : LINEAR_JERK_MAX_MPS3);
    if (t < t_cmd_stop) {
      a_pos = (axis.v >= -0.01) ? LINEAR_ACCEL_MAX_MPS2 : LINEAR_DECEL_MAX_MPS2;
      a_neg = (axis.v <= 0.01) ? LINEAR_ACCEL_MAX_MPS2 : LINEAR_DECEL_MAX_MPS2;
      j_max = slowing_or_rev ? LINEAR_DECEL_JERK_MAX_MPS3 : LINEAR_JERK_MAX_MPS3;
    }

    axis.step(raw_cmd, DT, a_pos, a_neg, j_max);

    const double cnt = std::floor(pos / DIST);
    const double meas = (cnt - prev_cnt) * DIST / DT;
    prev_cnt = cnt;

    if (t < t_cmd_stop) {
      if (res.t_first_move_s < 0.0 && std::fabs(meas) > 0.01) {
        res.t_first_move_s = t;
      }
      if (res.t_rise90_s < 0.0 && std::fabs(speed) >= 0.90 * std::fabs(v_cruise)) {
        res.t_rise90_s = t;
      }
    }

    const nara_motion::WheelPiSample s =
        pi.step(axis.v, meas, DT, raw_cmd, axis.a);
    const double pwm = s.zero_override ? 0.0 : s.pwm;

    if (t >= t_cmd_stop) {
      res.max_dpwm_pct = std::fmax(res.max_dpwm_pct, std::fabs(pwm - prev_pwm));
      res.min_speed = std::fmin(res.min_speed, speed);
      res.max_speed = std::fmax(res.max_speed, speed);
      res.min_pwm = std::fmin(res.min_pwm, pwm);
      res.max_pwm = std::fmax(res.max_pwm, pwm);
      if (s.zero_override && res.t_stop_s < 0.0) {
        res.t_stop_s = t - t_cmd_stop;
        res.dist_m = std::fabs(pos - pos_at_stop);
        res.zero_latched = true;
      }
    }
    prev_pwm = pwm;

    const double delayed = (1.0 - frac) * prev_u + frac * old_u;
    old_u = prev_u;
    prev_u = std::copysign(std::fmax(0.0, std::fabs(pwm) - p.deadband), pwm);
    speed = pole * speed + (1.0 - pole) * p.gain * delayed;
    if (t >= t_cmd_stop && creep_mps > 0.0 && !s.zero_override) {
      speed = std::fmax(speed, creep_mps);
    }
    pos += speed * DT;
  }
  return res;
}

void testFuzzScurve10000() {
  DeterministicRng rng(42);
  for (int trial = 0; trial < 10000; ++trial) {
    nara_motion::ScurveAxis ax;
    ax.v = rng.uniform(-1.5, 1.5);
    ax.a = rng.uniform(-2.5, 2.5);
    const double vf = (trial % 3 == 0) ? 0.0 : rng.uniform(-1.5, 1.5);
    const double a_acc = rng.uniform(0.4, 1.2);
    const double a_dec = rng.uniform(0.8, 2.2);
    const double jm = rng.uniform(2.0, 12.0);

    for (int step = 0; step < 450; ++step) {
      const double dt = rng.uniform(0.018, 0.035);
      const double a_pos = (ax.v >= -0.01) ? a_acc : a_dec;
      const double a_neg = (ax.v <= 0.01) ? a_acc : a_dec;
      const double prev_a = ax.a;
      ax.step(vf, dt, a_pos, a_neg, jm);
      assert(std::isfinite(ax.v) && std::isfinite(ax.a));
      assert(std::fabs(ax.a - prev_a) <= jm * dt + 1e-5);
      if (std::fabs(ax.v - vf) < 1e-5 && std::fabs(ax.a) < 1e-5) {
        break;
      }
    }
    assert(std::fabs(ax.v - vf) < 1e-3 && std::fabs(ax.a) < 1e-3);
  }
  std::cout << "[PASS] 10000/10000 random S-curve fuzz scenarios\n";
}

void testZeroOvershootAndNoReversePullback() {
  const double speeds[] = {0.10, 0.40, 0.70, 1.00, -0.40, -1.00};
  for (double v0 : speeds) {
    const SimStopResult rE = simulateStop(PLANT_E, v0);
    const SimStopResult rD = simulateStop(PLANT_D, v0);
    assert(rE.zero_latched && rD.zero_latched);
    if (v0 > 0.0) {
      assert(rE.min_speed >= -1e-6 && rD.min_speed >= -1e-6);
      assert(rE.min_pwm >= -1e-9 && rD.min_pwm >= -1e-9);
    } else {
      assert(rE.max_speed <= 1e-6 && rD.max_speed <= 1e-6);
      assert(rE.max_pwm <= 1e-9 && rD.max_pwm <= 1e-9);
    }
  }
  std::cout << "[PASS] Zero overshoot and zero reverse pullback across +/- speeds\n";
}

void testJerkAndDiscontinuityReduction() {
  const SimStopResult rE = simulateStop(PLANT_E, 0.70);
  const SimStopResult rD = simulateStop(PLANT_D, 0.70);
  assert(rE.zero_latched && rD.zero_latched);
  assert(rE.t_first_move_s > 0.0 && rE.t_first_move_s <= 0.12);
  assert(rD.t_first_move_s > 0.0 && rD.t_first_move_s <= 0.12);
  assert(rE.t_rise90_s > 0.0 && rE.t_rise90_s <= 0.68);
  assert(rD.t_rise90_s > 0.0 && rD.t_rise90_s <= 0.68);
  assert(rE.max_dpwm_pct < 11.0 && rD.max_dpwm_pct < 11.0);
  assert(rE.t_stop_s <= 0.32 && rD.t_stop_s <= 0.32);
  assert(rE.dist_m <= 0.15 && rD.dist_m <= 0.15);

  // Low-battery plant matching ~42% PWM at 0.70 m/s
  const PlantSpec LOW_BAT_E = {0.0215, 0.032, 0.040, lK_P, lK_I, 11.0};
  const SimStopResult rLow = simulateStop(
      LOW_BAT_E, 0.70, 0.0, false, PLANT_E.gain, PLANT_E.tau, PLANT_E.deadband);
  assert(rLow.zero_latched);
  assert(rLow.t_stop_s <= 0.34);
  assert(rLow.max_dpwm_pct < 11.5);
  assert(rLow.min_speed >= -1e-6);

  // Downhill creep fallback: latches zero_override within 0.30 s after v_ref -> 0
  nara_motion::ScurveAxis ax;
  nara_motion::WheelPiController pi(
      PLANT_E.kp, PLANT_E.ki, 0.0, PLANT_E.deadband,
      PLANT_E.gain, PLANT_E.tau, VELOCITY_FF_ALPHA);
  ax.v = 0.004;
  ax.a = 0.0;
  double t_latch = -1.0;
  for (int k = 0; k < 40; ++k) {
    ax.step(0.0, DT, LINEAR_ACCEL_MAX_MPS2, LINEAR_DECEL_MAX_MPS2, LINEAR_DECEL_JERK_MAX_MPS3);
    const nara_motion::WheelPiSample s = pi.step(ax.v, 0.04, DT, 0.0, ax.a);
    if (s.zero_override) {
      t_latch = (k + 1) * DT;
      break;
    }
  }
  assert(t_latch > 0.0 && t_latch <= 0.30);

  std::cout << "[PASS] Stop 0.70->0 m/s: E(start=" << rE.t_first_move_s
            << "s, t90=" << rE.t_rise90_s << "s, t=" << rE.t_stop_s
            << "s, d=" << rE.dist_m << "m, max|dPWM|=" << rE.max_dpwm_pct
            << "%), D(t=" << rD.t_stop_s << "s, d=" << rD.dist_m
            << "m, max|dPWM|=" << rD.max_dpwm_pct << "%), LowBat(t="
            << rLow.t_stop_s << "s, max|dPWM|=" << rLow.max_dpwm_pct << "%)\n";
}

void testSteadyStateImc330Preservation() {
  const double targets[] = {0.70, -0.60};
  for (double ref : targets) {
    nara_motion::ScurveAxis ax;
    nara_motion::WheelPiController pi(
        PLANT_E.kp, PLANT_E.ki, 0.0, PLANT_E.deadband,
        PLANT_E.gain, PLANT_E.tau, VELOCITY_FF_ALPHA);
    const double pole = std::exp(-DT / PLANT_E.tau);
    const double frac = PLANT_E.delay / DT - 1.0;
    double pos = 0.0, prev_cnt = 0.0, speed = 0.0, prev_u = 0.0, old_u = 0.0;
    const int n_steps = 334; // ~8.0 s
    for (int k = 0; k < n_steps; ++k) {
      const double a_pos = (ax.v >= -0.01) ? LINEAR_ACCEL_MAX_MPS2 : LINEAR_DECEL_MAX_MPS2;
      const double a_neg = (ax.v <= 0.01) ? LINEAR_ACCEL_MAX_MPS2 : LINEAR_DECEL_MAX_MPS2;
      ax.step(ref, DT, a_pos, a_neg, LINEAR_JERK_MAX_MPS3);
      const double cnt = std::floor(pos / DIST);
      const double meas = (cnt - prev_cnt) * DIST / DT;
      prev_cnt = cnt;
      const nara_motion::WheelPiSample s = pi.step(ax.v, meas, DT, ref, ax.a);
      const double pwm = s.zero_override ? 0.0 : s.pwm;
      const double delayed = (1.0 - frac) * prev_u + frac * old_u;
      old_u = prev_u;
      prev_u = std::copysign(std::fmax(0.0, std::fabs(pwm) - PLANT_E.deadband), pwm);
      speed = pole * speed + (1.0 - pole) * PLANT_E.gain * delayed;
      pos += speed * DT;
    }
    const double err_pct = 100.0 * std::fabs(speed - ref) / std::fabs(ref);
    assert(err_pct < 0.5);
  }
  std::cout << "[PASS] Steady-state IMC 330 tracking error < 0.5% (+0.70, -0.60 m/s)\n";
}

void testCoordinatedCurveStopping() {
  nara_motion::CoordinatedTwistProfiler prof;
  for (int k = 0; k < 100; ++k) {
    prof.step(0.70, 0.50, DT, false);
  }
  assert(std::fabs(prof.lin.v - 0.70) < 1e-4);
  assert(std::fabs(prof.ang.v - 0.50) < 1e-4);

  int lin_zero_k = -1;
  int ang_zero_k = -1;
  for (int k = 0; k < 120; ++k) {
    const nara_motion::TwistProfileSample out = prof.step(0.0, 0.0, DT, false);
    if (lin_zero_k < 0 && std::fabs(out.linear_vel) < 1e-5) {
      lin_zero_k = k;
    }
    if (ang_zero_k < 0 && std::fabs(out.angular_vel) < 1e-5) {
      ang_zero_k = k;
    }
  }
  assert(lin_zero_k >= 0 && ang_zero_k >= 0);
  assert((lin_zero_k >= ang_zero_k ? (lin_zero_k - ang_zero_k) : (ang_zero_k - lin_zero_k)) <= 1);
  std::cout << "[PASS] Coordinated curve stop synchronized (k_lin=" << lin_zero_k
            << ", k_ang=" << ang_zero_k << ")\n";
}

}  // namespace

int main() {
  testFuzzScurve10000();
  testZeroOvershootAndNoReversePullback();
  testJerkAndDiscontinuityReduction();
  testSteadyStateImc330Preservation();
  testCoordinatedCurveStopping();
  std::cout << "ALL CHECKS PASSED\n";
  return 0;
}
