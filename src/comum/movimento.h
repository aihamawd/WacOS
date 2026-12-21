#pragma once
// Analytical SwiftUI-style springs (spring(duration:bounce:)) ported to C++20.
// Frame-rate independent (60 Hz / 120 Hz / dropped frames land on the exact same curve)
// and interruptible mid-flight while preserving velocity.

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace movimento {

constexpr float kTau = 6.28318530717958647692f;
constexpr float kRestEpsilon = 1e-3f;
constexpr float kRestSteps = 16.0f;

struct Mola {
    float duracao = 0.5f;
    float bounce = 0.0f;

    constexpr Mola() = default;
    constexpr Mola(float d, float b) : duracao(d), bounce(b) {}

    static constexpr Mola Smooth()      { return { 0.50f, 0.00f }; }
    static constexpr Mola Snappy()      { return { 0.50f, 0.15f }; }
    static constexpr Mola Bouncy()      { return { 0.50f, 0.30f }; }
    static constexpr Mola Interactive() { return { 0.15f, 0.14f }; }
    static constexpr Mola Emerge()      { return { 0.45f, 0.00f }; }
    static constexpr Mola Recede()      { return { 0.30f, 0.00f }; }
    static constexpr Mola KnobSettle()  { return { 0.18f, 0.00f }; }

    constexpr Mola SemBounce() const {
        return { duracao * 0.8f, bounce < 0.0f ? bounce : 0.0f };
    }

    float Frequencia() const {
        return kTau / std::max(duracao, 1e-3f);
    }

    float Amortecimento() const {
        float b = std::clamp(bounce, -0.95f, 0.95f);
        return b >= 0.0f ? (1.0f - b) : (1.0f / (1.0f + b));
    }

    // Advance displacement x0 and velocity v0 by t seconds; returns {x, v}.
    std::pair<float, float> Solve(float x0, float v0, float t) const {
        float w0 = Frequencia();
        float zeta = Amortecimento();
        if (zeta < 1.0f) {
            float a = zeta * w0;
            float wd = w0 * std::sqrt(1.0f - zeta * zeta);
            float s = std::sin(wd * t);
            float c = std::cos(wd * t);
            float e = std::exp(-a * t);
            float b = (v0 + a * x0) / wd;
            return { e * (x0 * c + b * s), e * (v0 * c - (x0 * wd + a * b) * s) };
        }
        if (zeta == 1.0f) {
            float e = std::exp(-w0 * t);
            float b = v0 + w0 * x0;
            return { e * (x0 + b * t), e * (v0 - w0 * b * t) };
        }
        float q = std::sqrt(zeta * zeta - 1.0f);
        float r1 = -w0 * (zeta - q);
        float r2 = -w0 * (zeta + q);
        float c2 = (v0 - r1 * x0) / (r2 - r1);
        float c1 = x0 - c2;
        float e1 = std::exp(r1 * t);
        float e2 = std::exp(r2 * t);
        return { c1 * e1 + c2 * e2, c1 * r1 * e1 + c2 * r2 * e2 };
    }
};

struct Animado {
    float valor = 0.0f;
    float velocidade = 0.0f;
    float alvo = 0.0f;
    Mola mola = Mola::Smooth();

    constexpr Animado() = default;
    constexpr Animado(float v, Mola m) : valor(v), velocidade(0.0f), alvo(v), mola(m) {}

    void AnimarPara(float novoAlvo, Mola novaMola) {
        alvo = novoAlvo;
        mola = novaMola;
    }

    // Retarget with an initial launch velocity (lancamento=1 on zero-bounce spring gives pure exponential decay).
    void LancarPara(float novoAlvo, Mola novaMola, float lancamento = 1.0f) {
        float vel = (novoAlvo - valor) * novaMola.Frequencia() * std::max(0.0f, lancamento);
        bool maisRapido = (velocidade * vel > 0.0f) && (std::fabs(velocidade) > std::fabs(vel));
        if (!maisRapido) velocidade = vel;
        AnimarPara(novoAlvo, novaMola);
    }

    void Snap(float v) {
        valor = v;
        alvo = v;
        velocidade = 0.0f;
    }

    float PassoFloat() const {
        float a = std::fabs(alvo);
        return std::nextafterf(a, std::numeric_limits<float>::infinity()) - a;
    }

    float DistanciaTravada(float dt) const {
        float rastejo = mola.Frequencia() / (2.0f * mola.Amortecimento());
        return PassoFloat() / (rastejo * std::max(dt, 1e-3f));
    }

    bool EmRepouso() const {
        float desvio = valor - alvo;
        if (std::fabs(desvio) < kRestEpsilon && std::fabs(velocidade) < kRestEpsilon) return true;
        float limite = kRestSteps * PassoFloat();
        return std::fabs(desvio) <= limite &&
               std::hypot(desvio, velocidade / mola.Frequencia()) <= limite;
    }

    // Advance dt seconds (scaled by speedFactor; 1.0 = normal, 2.0 = twice as fast). Returns true while moving.
    bool Step(float dt, float speedFactor = 1.0f) {
        float scaledDt = dt * (speedFactor > 0.01f ? (1.0f / speedFactor) : 1.0f);
        if (EmRepouso()) {
            valor = alvo;
            velocidade = 0.0f;
            return false;
        }
        auto [x, v] = mola.Solve(valor - alvo, velocidade, scaledDt);
        if (!std::isfinite(x) || !std::isfinite(v)) {
            if (!std::isfinite(alvo)) alvo = std::isfinite(valor) ? valor : 0.0f;
            valor = alvo;
            velocidade = 0.0f;
            return false;
        }
        float novo = alvo + x;
        if (scaledDt > 0.0f && novo == valor && std::fabs(x) <= DistanciaTravada(scaledDt)) {
            valor = alvo;
            velocidade = 0.0f;
            return false;
        }
        valor = novo;
        velocidade = v;
        return true;
    }
};

}  // namespace movimento
