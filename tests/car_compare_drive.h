#pragma once
// THE CAR COMPARISON'S DRIVING TESTS (2026-12-04; tests/test_car_compare.cpp "[car_compare]"). One set of
// manoeuvres written once against a small interface (Plant), so that any car model can be put through the very
// same driving - the same throttle, brake, steering and path-following rules, the same measurements - and the
// numbers can be laid side by side. Plain C++, no engine headers: a car model outside this tree can be driven
// through it too (the comparison with the reference game's car model is made that way).
//
// Frame: the ground plan. X is the way the car faces at reset, Y to its left, Z up; a heading and a yaw rate
// are positive turning left. A steering angle (rad, the front wheels' own) is positive to the left.
// Every result is printed as one line "CMP <car> <metric> <value>" (a script lays the cars side by side).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace carcmp {

constexpr double kPi = 3.14159265358979323846;
constexpr double kG = 9.81;

// Surfaces: 0 tarmac, 1 gravel (a dirt road), 2 mud (soft ground).
struct Setup {
    int    surface = 0;
    double slope_deg = 0.0;      // the ground tilted: rising along the car's nose (across = false) or toward its left
    bool   across = false;
    bool   aids = true;          // the car's own driver aids (traction control, anti-lock, stability help) on or off
};
struct Ctl {
    double throttle = 0.0, brake = 0.0, hand = 0.0;
    bool   key = false;          // steer: a key -1..1 through the car's own steering layer (its lock limit and rates) ...
    double steer = 0.0;          // ... else the front wheels' angle, rad (+ left)
};
struct Obs {
    double t = 0.0, x = 0.0, y = 0.0, heading = 0.0;          // plan position (m), heading (rad, + left)
    double v_fwd = 0.0, v_lat = 0.0, yaw_rate = 0.0, speed = 0.0;
    double tilt_deg = 0.0;       // the car's up from the world's up
    double up_z = 1.0;           // the car's up, its vertical part (1 on its wheels, -1 on its roof)
    double roll = 0.0;           // rad about the car's nose, + its right side down
    double com_z = 0.0;          // the centre of mass's height
    double kinetic = 0.0;        // J, the car as one rigid thing
    double delta = 0.0;          // the front wheels' angle now (rad, + left)
    double roll_rate = 0.0;      // rad/s about the nose, + its right side going down
    int    contacts = 0;         // body contacts (not the tyres)
};
// What a crash scene adds to the flat ground (plan frame as at reset): a standing wall - solid where
// (p - wall_p) . wall_n < 0 - and a kerb: the ground `kerb_h` higher for Y < kerb_y (to the car's right).
struct Scene {
    bool   wall = false;
    double wall_px = 0.0, wall_py = 0.0, wall_nx = 1.0, wall_ny = 0.0;
    bool   kerb = false;
    double kerb_y = -100.0, kerb_h = 0.15;
};
class Plant {
public:
    virtual ~Plant() = default;
    virtual void   reset(const Setup& s) = 0;               // at rest on its wheels at the plan origin, facing +X, settled
    virtual void   step(const Ctl& c) = 0;                  // one step of dt()
    virtual Obs    obs() const = 0;
    virtual double dt() const = 0;
    virtual double wheelbase() const = 0;
    virtual double half_length() const = 0;                 // from the centre of mass to the nose / to the side
    virtual double half_width() const = 0;
    virtual void   set_scene(const Scene& s) = 0;
    // a change of the car's speed (plan frame, m/s; z up) and a roll rate about its nose (+: right side down)
    virtual void   throw_by(double vx, double vy, double vz, double roll_rate) = 0;
};

inline void out(const char* car, const char* key, double v) { std::printf("CMP %s %s %.4g\n", car, key, v); }
inline double beta_deg(const Obs& o) { return std::atan2(o.v_lat, std::max(std::abs(o.v_fwd), 0.5)) * 180.0 / kPi; }
inline double wrap(double a) { return std::remainder(a, 2.0 * kPi); }

// The driver's small helpers: a speed held with the throttle, a straight line held with the wheel.
struct Drv {
    Plant& p;
    Obs o;
    Ctl c;
    double psi0 = 0.0;
    explicit Drv(Plant& pp) : p(pp) { o = p.obs(); psi0 = o.heading; }
    void tick() { p.step(c); o = p.obs(); }
    double hold(double v) const { return std::clamp(0.25 + (v - o.v_fwd) * 0.5, 0.0, 1.0); }
    void straight() { c.key = false; c.steer = std::clamp(-1.2 * wrap(o.heading - psi0) - 0.25 * o.yaw_rate, -0.08, 0.08); }
    bool reach(double v, double limit_s = 60.0) {
        const double t0 = o.t;
        while (o.v_fwd < v && o.t - t0 < limit_s) { c.throttle = 1.0; c.brake = 0.0; c.hand = 0.0; straight(); tick(); }
        for (double t1 = o.t; o.t - t1 < 1.0;) { c.throttle = hold(v); straight(); tick(); }
        return o.v_fwd > v - 1.0;
    }
    void run(double s) { for (double t1 = o.t; o.t - t1 < s;) tick(); }
};

// Following a circle: the centre to the left (R > 0) of where the car is now, a pure-pursuit aim point ahead on
// it plus a little on the distance from it; returns the distance error (m, + outside).
struct Circle {
    double cx = 0.0, cy = 0.0, R = 50.0, ie = 0.0;
    void start(const Obs& o, double r) { R = r; cx = o.x - std::sin(o.heading) * r; cy = o.y + std::cos(o.heading) * r; ie = 0.0; }
    double steer(const Obs& o, double L, double dt, double& e) {
        const double dx = o.x - cx, dy = o.y - cy, d = std::hypot(dx, dy);
        e = d - R;
        const double th = std::atan2(dy, dx), ld = std::max(6.0, 0.6 * o.speed);
        const double ta = th + ld / R;
        const double tx = cx + R * std::cos(ta) - o.x, ty = cy + R * std::sin(ta) - o.y;
        const double lx = tx * std::cos(o.heading) + ty * std::sin(o.heading), ly = -tx * std::sin(o.heading) + ty * std::cos(o.heading);
        const double a = std::atan2(ly, lx);
        ie = std::clamp(ie + e * dt, -20.0, 20.0);
        return std::clamp(std::atan(2.0 * L * std::sin(a) / ld) + 0.015 * e + 0.004 * ie, -0.65, 0.65);
    }
};

// ---- 1. straight line: 0-100, 0-160, the top speed
inline void accel(Plant& p, const char* car) {
    p.reset(Setup{});
    Drv D(p);
    double t100 = -1, t160 = -1, top = 0, last_gain_t = D.o.t, best = 0;
    const double t0 = D.o.t;
    while (D.o.t - t0 < 90.0) {
        D.c.throttle = 1.0; D.straight(); D.tick();
        const double kmh = D.o.v_fwd * 3.6;
        if (t100 < 0 && kmh >= 100.0) t100 = D.o.t - t0;
        if (t160 < 0 && kmh >= 160.0) t160 = D.o.t - t0;
        top = std::max(top, kmh);
        if (kmh > best + 0.2) { best = kmh; last_gain_t = D.o.t; }
        if (D.o.t - last_gain_t > 6.0) break;          // (no more speed for 6 s: that is its top)
    }
    out(car, "t100_s", t100); out(car, "t160_s", t160); out(car, "top_kmh", top);
}

// ---- 2. braking from `kmh` to a stop on a straight
inline void brake(Plant& p, const char* car, const Setup& s, double kmh, const char* tag) {
    p.reset(s);
    Drv D(p);
    D.reach(kmh / 3.6 + 1.0);
    while (D.o.v_fwd > kmh / 3.6) { D.c.throttle = 0.0; D.straight(); D.tick(); }
    const double x0 = D.o.x, y0 = D.o.y, t0 = D.o.t, v0 = D.o.speed;
    double bmax = 0.0, rmax = 0.0;
    while (D.o.speed > 0.3 && D.o.t - t0 < 15.0) {
        D.c.throttle = 0.0; D.c.brake = 1.0; D.straight(); D.tick();
        bmax = std::max(bmax, std::abs(beta_deg(D.o))); rmax = std::max(rmax, std::abs(D.o.yaw_rate));
    }
    const std::string k = std::string("brake") + tag;
    out(car, (k + "_m").c_str(), std::hypot(D.o.x - x0, D.o.y - y0));
    out(car, (k + "_g").c_str(), v0 / std::max(D.o.t - t0, 0.01) / kG);
    out(car, (k + "_slip_deg").c_str(), bmax);
}

// ---- 3. the steady circle: speed raised slowly on a circle of R m until it cannot be held; the most lateral g,
// the understeer gradient (deg of steering per g above what the circle's geometry asks), the slip angle, and how
// it lets go (its body slip angle when it does: small = the nose ran wide, large = the tail came round)
inline void skidpad(Plant& p, const char* car, const Setup& s, double R, const char* tag) {
    p.reset(s);
    Drv D(p);
    D.reach(8.0);
    Circle C; C.start(D.o, R);
    const double L = p.wheelbase(), dt = p.dt();
    const double t0 = D.o.t;
    double v_t = 8.0, best = 0.0, sxx = 0, sx = 0, sy = 0, sxy = 0; int n = 0;
    std::vector<double> win, wbeta;
    // (THE STEADY GRIP, 2026-12-05: pad_g is the best 1 s mean on the circle, and a car that spins at the end reads high in
    //  the half second its tail swings out. pad_ss_g takes only windows in which the slip angle moved less than a degree,
    //  that ended a second or more before the run did (spun or run wide): the grip it held, not the start of a spin.)
    std::vector<std::pair<double, double>> ss;      // (window's end time, its mean) for the steady windows
    double out_t = 0.0, beta_end = 0.0, beta_05 = 0.0, roll_05 = 0.0; int n05 = 0;
    const size_t W = size_t(1.0 / dt);
    while (D.o.t - t0 < 120.0) {
        double e = 0.0;
        D.c.key = false; D.c.steer = C.steer(D.o, L, dt, e);
        if (D.o.t - t0 > 4.0) v_t += 0.15 * dt;
        D.c.throttle = D.hold(v_t); D.c.brake = 0.0;
        D.tick();
        const double ay = D.o.speed * D.o.yaw_rate / kG;
        if (D.o.t - t0 > 4.0 && std::abs(e) < 1.5) {
            win.push_back(ay); if (win.size() > W) win.erase(win.begin());
            wbeta.push_back(beta_deg(D.o)); if (wbeta.size() > W) wbeta.erase(wbeta.begin());
            if (win.size() == W) {
                double m = 0; for (double a : win) m += a; best = std::max(best, m / double(W));
                const auto mm = std::minmax_element(wbeta.begin(), wbeta.end());
                if (*mm.second - *mm.first < 1.0) ss.push_back({ D.o.t, m / double(W) });
            }
            if (ay > 0.10 && ay < 0.45) { const double x = ay, y = (D.o.delta - std::atan(L / R)) * 180.0 / kPi; sx += x; sy += y; sxx += x * x; sxy += x * y; ++n; }
            if (ay > 0.45 && ay < 0.55) { beta_05 += beta_deg(D.o); roll_05 += D.o.roll * 180.0 / kPi; ++n05; }
        } else { win.clear(); wbeta.clear(); }
        out_t = std::abs(e) > 3.0 ? out_t + dt : 0.0;
        beta_end = beta_deg(D.o);
        if (out_t > 0.5 || std::abs(beta_end) > 25.0 || v_t > 45.0) break;
    }
    double steady = 0.0;
    for (const auto& w : ss) if (w.first < D.o.t - 1.0) steady = std::max(steady, w.second);
    const double K = n > 10 ? (n * sxy - sx * sy) / std::max(n * sxx - sx * sx, 1e-9) : 0.0;
    const std::string k = std::string("pad") + tag;
    out(car, (k + "_g").c_str(), best);
    out(car, (k + "_ss_g").c_str(), steady);
    out(car, (k + "_us_deg_per_g").c_str(), K);
    out(car, (k + "_steer_excess_03g_deg").c_str(), n > 10 ? (sy - K * sx) / n + K * 0.3 : 0.0);     // (the steering past the circle's geometry at 0.3 g)
    out(car, (k + "_slip_at_05g_deg").c_str(), n05 ? beta_05 / n05 : 0.0);
    out(car, (k + "_roll_at_05g_deg").c_str(), n05 ? roll_05 / n05 : 0.0);
    out(car, (k + "_slip_at_limit_deg").c_str(), beta_end);
}

// ---- 4. a step of the steering at 80 km/h (the front wheels to `d` rad in 0.1 s, held; speed held)
inline void step_steer(Plant& p, const char* car, double kmh, double d) {
    p.reset(Setup{});
    Drv D(p);
    D.reach(kmh / 3.6);
    for (double t1 = D.o.t; D.o.t - t1 < 1.0;) { D.c.throttle = D.hold(kmh / 3.6); D.straight(); D.tick(); }
    const double t0 = D.o.t, v = kmh / 3.6;
    std::vector<double> ts, rs;
    double bss = 0.0, roll = 0.0; int nb = 0;
    while (D.o.t - t0 < 5.0) {
        const double tt = D.o.t - t0;
        D.c.key = false; D.c.steer = d * std::min(1.0, tt / 0.1);
        D.c.throttle = D.hold(v);
        D.tick();
        ts.push_back(D.o.t - t0); rs.push_back(D.o.yaw_rate);
        if (D.o.t - t0 > 4.0) { bss += beta_deg(D.o); roll += D.o.roll * 180.0 / kPi; ++nb; }
    }
    double rss = 0.0; int m = 0;
    for (size_t i = 0; i < ts.size(); ++i) if (ts[i] > 4.0) { rss += rs[i]; ++m; }
    rss /= std::max(m, 1);
    double t90 = -1, peak = 0, settle = 0;
    for (size_t i = 0; i < ts.size(); ++i) {
        if (t90 < 0 && rs[i] >= 0.9 * rss) t90 = ts[i];
        peak = std::max(peak, rs[i]);
        if (std::abs(rs[i] - rss) > 0.05 * std::abs(rss)) settle = ts[i];
    }
    const double ay = v * rss / kG;
    out(car, "step_rise_s", t90 - 0.05);                     // (from the steering's half-way point)
    out(car, "step_overshoot_pct", 100.0 * (peak - rss) / std::max(std::abs(rss), 1e-6));
    out(car, "step_settle_s", settle - 0.05);
    out(car, "step_ay_g", ay);
    out(car, "step_yaw_gain_share", rss / std::max(v * d / p.wheelbase(), 1e-6));     // (of a car that went where its wheels point)
    out(car, "step_slip_deg", nb ? bss / nb : 0.0);
    out(car, "step_roll_deg_per_g", nb ? roll / nb / std::max(ay, 0.05) : 0.0);
}

// ---- 5. one sine of the steering at 100 km/h (amplitude a rad, f Hz), then straight: the yaw's lag behind the
// steering, its peak, the body slip, and the yaw left one second after the wheel is straight again (of the peak)
inline void sine_steer(Plant& p, const char* car, double kmh, double a, double f) {
    p.reset(Setup{});
    Drv D(p);
    D.reach(kmh / 3.6);
    const double t0 = D.o.t, v = kmh / 3.6, T = 1.0 / f;
    double rpk = 0, trpk = 0, bmax = 0, rafter = 0;
    while (D.o.t - t0 < T + 3.0) {
        const double tt = D.o.t - t0;
        D.c.key = false; D.c.steer = tt < T ? a * std::sin(2.0 * kPi * f * tt) : 0.0;
        D.c.throttle = D.hold(v);
        D.tick();
        if (tt < 0.5 * T && D.o.yaw_rate > rpk) { rpk = D.o.yaw_rate; trpk = tt; }
        bmax = std::max(bmax, std::abs(beta_deg(D.o)));
        if (std::abs(tt - (T + 1.0)) < 0.5 * p.dt()) rafter = std::abs(D.o.yaw_rate);
    }
    out(car, "sine_yaw_peak", rpk);
    out(car, "sine_lag_s", trpk - 0.25 * T);
    out(car, "sine_slip_deg", bmax);
    out(car, "sine_yaw_after_1s_share", rafter / std::max(rpk, 1e-6));
}

// ---- 6. a quick left-right on the KEY at 100 km/h (each car's own steering layer), then hands off
inline void lane_key(Plant& p, const char* car) {
    p.reset(Setup{});
    Drv D(p);
    const double v = 100.0 / 3.6;
    D.reach(v);
    const double t0 = D.o.t, y0 = D.o.y;
    double bmax = 0, rmax = 0, busy = 0, dmax = 0;
    while (D.o.t - t0 < 6.0) {
        const double tt = D.o.t - t0;
        D.c.key = true; D.c.steer = tt < 0.6 ? 1.0 : tt < 1.2 ? -1.0 : 0.0;
        D.c.throttle = D.hold(v);
        D.tick();
        bmax = std::max(bmax, std::abs(beta_deg(D.o))); rmax = std::max(rmax, std::abs(D.o.yaw_rate));
        dmax = std::max(dmax, std::abs(D.o.delta));
        if (tt > 1.2 && (std::abs(D.o.yaw_rate) > 0.04 || std::abs(beta_deg(D.o)) > 1.0)) busy = tt - 1.2;
    }
    out(car, "lane_slip_deg", bmax); out(car, "lane_yaw_max", rmax); out(car, "lane_settle_s", busy);
    out(car, "lane_wheel_deg", dmax * 180.0 / kPi); out(car, "lane_heading_change_deg", std::abs(wrap(D.o.heading - D.psi0)) * 180.0 / kPi);
    (void)y0;
}

// ---- 6b. the key held over at 90 km/h on the throttle (each car's own steering layer: as far as it lets the wheel go),
// the throttle lifted after 2.5 s with the key still held: the slip it takes after (the tail tucking in or stepping out)
inline void lift_key(Plant& p, const char* car) {
    p.reset(Setup{});
    Drv D(p);
    const double v = 90.0 / 3.6;
    D.reach(v);
    const double t0 = D.o.t;
    double bmax = 0.0, bend = 0.0, turned = 0.0, hp = D.o.heading;
    while (D.o.t - t0 < 5.0) {
        const double tt = D.o.t - t0;
        D.c.key = true; D.c.steer = 1.0;
        D.c.throttle = tt < 2.5 ? D.hold(v) : 0.0;
        D.tick();
        if (tt > 2.5) { bmax = std::max(bmax, std::abs(beta_deg(D.o))); turned += wrap(D.o.heading - hp); }
        hp = D.o.heading;
        bend = beta_deg(D.o);
    }
    out(car, "liftkey_slip_deg", bmax);
    out(car, "liftkey_slip_end_deg", std::abs(bend));
    out(car, "liftkey_turned_deg", std::abs(turned) * 180.0 / kPi);
}

// ---- 7. a bend of R m at `kmh` held on the circle, then the wheel held where it is and ... (`what`: 0 the throttle
// lifted, 1 full brake): how far the car turns in (its path's curvature after 1 s, of before), the slip it takes
inline void bend_event(Plant& p, const char* car, const Setup& s, double R, double kmh, int what, const char* tag) {
    p.reset(s);
    Drv D(p);
    const double v = kmh / 3.6, L = p.wheelbase(), dt = p.dt();
    D.reach(std::min(v, 12.0));
    Circle C; C.start(D.o, R);
    double dsum = 0; int dn = 0;
    for (double t1 = D.o.t; D.o.t - t1 < 9.0;) {
        double e;
        D.c.key = false; D.c.steer = C.steer(D.o, L, dt, e);
        D.c.throttle = D.o.t - t1 < 5.0 ? (D.o.v_fwd < v ? 0.6 : D.hold(v)) : D.hold(v);
        D.tick();
        if (D.o.t - t1 > 8.5) { dsum += D.o.delta; ++dn; }
    }
    const double dhold = dsum / std::max(dn, 1), k0 = D.o.yaw_rate / std::max(D.o.speed, 1.0), b0 = beta_deg(D.o), r0 = D.o.yaw_rate;
    const double t0 = D.o.t;
    double bmax = 0, k1 = 0, rmax = 0, turned = 0, hprev = D.o.heading;
    const double x0 = D.o.x, y0 = D.o.y;
    while (D.o.t - t0 < 3.0 && D.o.speed > 0.5) {
        D.c.steer = dhold; D.c.throttle = 0.0; D.c.brake = what == 1 ? 1.0 : 0.0;
        D.tick();
        bmax = std::max(bmax, std::abs(beta_deg(D.o) - b0));
        rmax = std::max(rmax, D.o.yaw_rate / std::max(std::abs(r0), 1e-3));
        turned += wrap(D.o.heading - hprev); hprev = D.o.heading;
        if (std::abs(D.o.t - t0 - 1.0) < 0.5 * dt) k1 = D.o.yaw_rate / std::max(D.o.speed, 1.0);
    }
    const std::string k = std::string(what == 0 ? "lift" : "bbrake") + tag;
    out(car, (k + "_turn_in").c_str(), k1 / std::max(k0, 1e-4));        // (> 1: tucks in; < 1: runs wide)
    out(car, (k + "_slip_deg").c_str(), bmax);
    out(car, (k + "_yaw_peak_share").c_str(), rmax);
    if (what == 1) out(car, (k + "_stop_m").c_str(), std::hypot(D.o.x - x0, D.o.y - y0));
    (void)turned;
}

// ---- 8. the foot down on full lock from 40 km/h (the key), 5 s
inline void power_lock(Plant& p, const char* car, const Setup& s, const char* tag) {
    p.reset(s);
    Drv D(p);
    D.reach(40.0 / 3.6);
    const double t0 = D.o.t;
    double bmax = 0, turned = 0, hp = D.o.heading;
    while (D.o.t - t0 < 5.0) {
        D.c.key = true; D.c.steer = 1.0; D.c.throttle = 1.0;
        D.tick();
        bmax = std::max(bmax, std::abs(beta_deg(D.o)));
        turned += wrap(D.o.heading - hp); hp = D.o.heading;
    }
    const std::string k = std::string("power") + tag;
    out(car, (k + "_slip_deg").c_str(), bmax);
    out(car, (k + "_turned_deg").c_str(), turned * 180.0 / kPi);
    out(car, (k + "_end_kmh").c_str(), D.o.speed * 3.6);
}

// ---- 9. the handbrake on full lock at 70 km/h (the key; the handbrake from 0.3 s), 1.6 s
inline void handbrake(Plant& p, const char* car) {
    p.reset(Setup{});
    Drv D(p);
    D.reach(70.0 / 3.6);
    const double t0 = D.o.t;
    double rmax = 0, turned = 0, hp = D.o.heading, bmax = 0;
    while (D.o.t - t0 < 1.6) {
        D.c.key = true; D.c.steer = 1.0; D.c.throttle = 0.0; D.c.hand = D.o.t - t0 > 0.3 ? 1.0 : 0.0;
        D.tick();
        rmax = std::max(rmax, std::abs(D.o.yaw_rate));
        turned += wrap(D.o.heading - hp); hp = D.o.heading;
        bmax = std::max(bmax, std::abs(beta_deg(D.o)));
    }
    out(car, "hand_yaw_max", rmax); out(car, "hand_turned_deg", turned * 180.0 / kPi); out(car, "hand_slip_deg", bmax);
    out(car, "hand_end_kmh", D.o.speed * 3.6);
}

// ---- 10. standing on a slope (`deg`, nose up the hill or across it) on the brake / on the handbrake: how far it
// creeps in 5 s; and a hill start up it (full throttle from the brake): seconds to 20 km/h, how far it rolls back
inline void slope(Plant& p, const char* car, double deg) {
    for (int k = 0; k < 3; ++k) {
        Setup s; s.slope_deg = deg; s.across = k == 2;
        p.reset(s);
        Drv D(p);
        D.c.brake = k == 1 ? 0.0 : 1.0; D.c.hand = k == 1 ? 1.0 : 0.0;
        D.run(2.0);
        const double x0 = D.o.x, y0 = D.o.y;
        double vmax = 0;
        for (double t1 = D.o.t; D.o.t - t1 < 5.0;) { D.tick(); vmax = std::max(vmax, D.o.speed); }
        const char* nm = k == 0 ? "slope_brake_creep_m" : k == 1 ? "slope_hand_creep_m" : "slope_across_creep_m";
        out(car, nm, std::hypot(D.o.x - x0, D.o.y - y0));
    }
    Setup s; s.slope_deg = deg;
    p.reset(s);
    Drv D(p);
    D.c.brake = 1.0; D.run(1.5);
    const double t0 = D.o.t, x0 = D.o.x;
    double back = 0, t20 = -1;
    while (D.o.t - t0 < 20.0) {
        D.c.brake = 0.0; D.c.throttle = 1.0; D.straight(); D.tick();
        back = std::min(back, D.o.x - x0);
        if (D.o.v_fwd * 3.6 >= 20.0) { t20 = D.o.t - t0; break; }
    }
    out(car, "hill_start_t20_s", t20); out(car, "hill_start_rollback_m", -back);
}

// ---------------------------------------------------------------------------------------------------------------
// CRASHES. The same throws and walls on both: the car driven up to speed (or thrown), then the scene.
struct Hit { double e = 0, peak_g = 0, energy_left = 0, spin = 0, tilt = 0, along = 0, rest_s = 0; };
// a wall at `kmh`: way 0 head-on, 1 glancing (the path 30 degrees off the wall's face, its right front meets it), 2 side-on
inline Hit wall(Plant& p, int way, double kmh) {
    Hit r;
    p.reset(Setup{});
    Drv D(p);
    const double v = kmh / 3.6;
    double gx = 1.0, gy = 0.0;
    if (way == 2) { gx = 0.0; gy = -1.0; p.throw_by(0.0, -v, 0.0, 0.0); D.tick(); }
    else { D.reach(v + 0.3); while (D.o.v_fwd > v) { D.c.throttle = 0.0; D.straight(); D.tick(); } }
    double nx = -gx, ny = -gy;
    if (way == 1) { nx = -std::cos(kPi / 3.0); ny = -std::sin(kPi / 3.0); }      // (the face 30 degrees off the path, to the right)
    // (the wall through the point of the car that meets it first - the nose's middle, the right front corner, the
    //  right side's middle - put 3 m on along the path; the car faces +X at the plan origin's heading)
    Scene sc; sc.wall = true; sc.wall_nx = nx; sc.wall_ny = ny;
    const double fx = way == 2 ? 0.0 : p.half_length(), fy = way == 0 ? 0.0 : -p.half_width();
    const double ch = std::cos(D.o.heading), sh = std::sin(D.o.heading);
    sc.wall_px = D.o.x + fx * ch - fy * sh + gx * 3.0; sc.wall_py = D.o.y + fx * sh + fy * ch + gy * 3.0;
    p.set_scene(sc);
    const double vx0 = D.o.v_fwd * std::cos(D.o.heading) - D.o.v_lat * std::sin(D.o.heading);
    const double vy0 = D.o.v_fwd * std::sin(D.o.heading) + D.o.v_lat * std::cos(D.o.heading);
    const double vn0 = -(vx0 * nx + vy0 * ny);
    const double tx = vx0 + nx * vn0, ty = vy0 + ny * vn0, vt0 = std::hypot(tx, ty);
    const double e0 = D.o.kinetic;
    double t_hit = -1, vn_out = 0;
    std::vector<double> vh;
    const double win = 0.025;
    const size_t W = std::max<size_t>(1, size_t(win / p.dt() + 0.5));
    for (double t1 = D.o.t; D.o.t - t1 < 14.0;) {
        D.c = Ctl{}; D.c.brake = (t_hit >= 0 && D.o.t - t_hit > 0.5) ? 1.0 : 0.0;
        D.tick();
        const double vx = D.o.v_fwd * std::cos(D.o.heading) - D.o.v_lat * std::sin(D.o.heading);
        const double vy = D.o.v_fwd * std::sin(D.o.heading) + D.o.v_lat * std::cos(D.o.heading);
        const double vn = -(vx * nx + vy * ny);
        vh.push_back(vn);
        if (vh.size() > W) r.peak_g = std::max(r.peak_g, (vh[vh.size() - 1 - W] - vn) / win / kG);
        if (t_hit < 0 && D.o.contacts > 0 && vn < vn0 - 0.5) t_hit = D.o.t;
        if (t_hit >= 0) {
            const double since = D.o.t - t_hit;
            if (since < 1.0) vn_out = std::max(vn_out, -vn);
            if (since < 1.5) r.spin = std::max(r.spin, std::abs(D.o.yaw_rate));
            r.tilt = std::max(r.tilt, D.o.tilt_deg);
            if (std::abs(since - 0.4) < 0.5 * p.dt()) { r.energy_left = D.o.kinetic / std::max(e0, 1.0); r.along = vt0 > 0.5 ? (vx * tx + vy * ty) / (vt0 * vt0) : 0.0; }
            r.rest_s = since;
            if (since > 0.5 && D.o.speed < 0.3 && std::abs(D.o.yaw_rate) < 0.2) break;
        }
    }
    r.e = vn_out / std::max(vn0, 0.1);
    return r;
}
struct Trip { double tilt = 0, turns = 0, slid = 0, up_end = 1, rest_s = 0; };
// sideways at `kmh` to the car's right into a kerb `h` high, `run_up` m beyond its right wheels; or (roll_rate != 0)
// a roll begun on flat ground: thrown sideways, rolling toward its right, a little up
inline Trip trip(Plant& p, double kmh, double h, double run_up, double roll_rate = 0.0) {
    Trip r;
    p.reset(Setup{});
    Drv D(p);
    if (roll_rate == 0.0) { Scene sc; sc.kerb = true; sc.kerb_h = h; sc.kerb_y = D.o.y - (p.half_width() + run_up); p.set_scene(sc); }
    p.throw_by(0.0, -kmh / 3.6, roll_rate != 0.0 ? 2.5 : 0.0, roll_rate);
    const double x0 = D.o.x, y0 = D.o.y;
    double roll = 0;
    for (double t1 = D.o.t; D.o.t - t1 < 25.0;) {
        D.c = Ctl{}; D.c.brake = D.o.t - t1 > 1.0 ? 1.0 : 0.0;
        D.tick();
        roll += D.o.roll_rate * p.dt();
        r.tilt = std::max(r.tilt, D.o.tilt_deg);
        r.rest_s = D.o.t - t1;
        if (D.o.t - t1 > 1.0 && D.o.speed < 0.3 && std::abs(D.o.yaw_rate) < 0.2 && std::abs(D.o.roll_rate) < 0.2) break;
    }
    r.turns = std::abs(roll) / (2.0 * kPi);
    r.slid = std::hypot(D.o.x - x0, D.o.y - y0);
    r.up_end = D.o.up_z;
    return r;
}
// (a roll begun: thrown sideways at 60 km/h, 2.5 m/s up, rolling at 5 rad/s - how far it goes on rolling)
inline void roll_begun(Plant& p, const char* car) {
    const Trip rb = trip(p, 60.0, 0.0, 0.0, 5.0);
    out(car, "roll5_turns", rb.turns); out(car, "roll5_slid_m", rb.slid); out(car, "roll5_rest_s", rb.rest_s); out(car, "roll5_up_end", rb.up_end);
}
inline void crashes(Plant& p, const char* car) {
    const char* nm[3] = { "wall_head", "wall_glance", "wall_side" };
    for (int w = 0; w < 3; ++w) {
        const Hit h = wall(p, w, 60.0);
        const std::string k = nm[w];
        out(car, (k + "_bounce").c_str(), h.e); out(car, (k + "_peak_g").c_str(), h.peak_g);
        out(car, (k + "_energy_left").c_str(), h.energy_left); out(car, (k + "_spin").c_str(), h.spin);
        out(car, (k + "_tilt_deg").c_str(), h.tilt);
        if (w == 1) out(car, (k + "_along_kept").c_str(), h.along);
    }
    for (double kmh : { 20.0, 30.0, 40.0, 50.0, 60.0 }) {
        const Trip t = trip(p, kmh, 0.15, 0.3);
        char k[64];
        std::snprintf(k, sizeof k, "kerb%02.0f_tilt_deg", kmh); out(car, k, t.tilt);
        std::snprintf(k, sizeof k, "kerb%02.0f_turns", kmh); out(car, k, t.turns);
    }
    double t45 = -1, t90 = -1, roof = -1;
    for (double kmh = 10.0; kmh <= 80.0; kmh += 2.0) {
        const Trip t = trip(p, kmh, 0.15, 0.3);
        if (t45 < 0 && t.tilt > 45.0) t45 = kmh;
        if (t90 < 0 && t.tilt > 90.0) t90 = kmh;
        if (roof < 0 && t.up_end < -0.5) roof = kmh;
        if (t90 > 0 && roof > 0) break;
    }
    out(car, "kerb_tilt45_kmh", t45); out(car, "kerb_side_kmh", t90); out(car, "kerb_roof_kmh", roof);
    roll_begun(p, car);
}

// ---- everything (`what`: a comma list of groups, empty: all)
inline bool want(const std::string& what, const char* g) { return what.empty() || ("," + what + ",").find(std::string(",") + g + ",") != std::string::npos; }
inline void all(Plant& p, const char* car, const std::string& what = "") {
    Setup off; off.aids = false;
    Setup gravel; gravel.surface = 1;
    Setup mud; mud.surface = 2;
    if (want(what, "accel")) accel(p, car);
    if (want(what, "brake")) { brake(p, car, Setup{}, 100.0, ""); brake(p, car, off, 100.0, "_noaid"); brake(p, car, gravel, 80.0, "_gravel80"); brake(p, car, mud, 80.0, "_mud80"); }
    if (want(what, "pad")) { skidpad(p, car, Setup{}, 50.0, ""); skidpad(p, car, gravel, 50.0, "_gravel"); skidpad(p, car, mud, 50.0, "_mud"); }
    if (want(what, "step")) step_steer(p, car, 80.0, 0.02);
    if (want(what, "sine")) sine_steer(p, car, 100.0, 0.015, 0.5);
    if (want(what, "lane")) lane_key(p, car);
    if (want(what, "liftkey")) lift_key(p, car);
    if (want(what, "lift")) bend_event(p, car, Setup{}, 100.0, 90.0, 0, "");
    if (want(what, "bbrake")) { bend_event(p, car, Setup{}, 100.0, 80.0, 1, ""); bend_event(p, car, off, 100.0, 80.0, 1, "_noaid"); }
    if (want(what, "power")) { power_lock(p, car, Setup{}, ""); power_lock(p, car, off, "_noaid"); }
    if (want(what, "hand")) handbrake(p, car);
    if (want(what, "slope")) slope(p, car, 15.0);
    if (want(what, "crash")) crashes(p, car);
    else if (want(what, "roll")) roll_begun(p, car);
}

}  // namespace carcmp
