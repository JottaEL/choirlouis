#pragma once

#include <vector>
#include <array>
#include <cmath>
#include <algorithm>
#include <random>
#include <cstdint>

// Motor de "armonizador": detecta el tono de tu grabacion (YIN) y genera
// copias con otro tono (TD-PSOLA, conserva el timbre de la voz).
namespace VoiceEngine
{
    constexpr double kPi = 3.14159265358979323846;

    // steps = grados de la escala sobre la nota cantada, octaves = octavas extra
    struct VoiceDef { const char* name; int steps; int octaves; float pan; float gain; };

    inline constexpr VoiceDef voiceDefs[8] =
    {
        { "Bajo",     0, -1, -0.50f, 1.00f },
        { "Bajo 5ta", 4, -1,  0.35f, 0.90f },
        { "Tenor",    2, -1, -0.20f, 0.90f },
        { "Alto",     0,  0,  0.60f, 1.00f },
        { "Alto 3ra", 2,  0, -0.60f, 0.90f },
        { "Alto 5ta", 4,  0,  0.20f, 0.90f },
        { "Soprano",  0,  1, -0.30f, 0.70f },
        { "Sop 3ra",  2,  1,  0.45f, 0.60f }
    };

    inline std::vector<int> scaleIntervals (int idx)
    {
        switch (idx)
        {
            case 1:  return { 0, 2, 3, 5, 7, 8, 10 };   // menor
            case 2:  return { 0, 2, 4, 7, 9 };          // pentatonica mayor
            case 3:  return { 0, 3, 5, 7, 10 };         // pentatonica menor
            default: return { 0, 2, 4, 5, 7, 9, 11 };   // mayor
        }
    }

    // ------------------------------------------------------------------
    struct PitchTrack
    {
        double sr = 44100.0;
        int hop = 256;
        int offset = 0;
        std::vector<float> f0;   // Hz, 0 = sin tono

        int frameAt (int sample) const
        {
            if (f0.empty()) return -1;
            const int i = (int) std::lround ((double) (sample - offset) / (double) hop);
            return std::clamp (i, 0, (int) f0.size() - 1);
        }
    };

    inline PitchTrack trackPitch (const std::vector<float>& x, double sr)
    {
        PitchTrack pt;
        pt.sr = sr;

        const int decim = std::max (1, (int) std::lround (sr / 11025.0));
        const double dsr = sr / (double) decim;
        const size_t nd = x.size() / (size_t) decim;

        std::vector<float> d (nd);
        for (size_t i = 0; i < nd; ++i)
        {
            float s = 0.f;
            for (int k = 0; k < decim; ++k) s += x[i * (size_t) decim + (size_t) k];
            d[i] = s / (float) decim;
        }

        const int W = 512, hopD = 64;
        const int tauMin = std::max (2, (int) (dsr / 900.0));
        const int tauMax = (int) (dsr / 70.0);
        pt.hop = hopD * decim;
        pt.offset = (W / 2) * decim;

        std::vector<float> cm ((size_t) tauMax + 2, 1.f);

        for (size_t start = 0; start + (size_t) (W + tauMax + 2) < nd; start += (size_t) hopD)
        {
            float e = 0.f;
            for (int i = 0; i < W; ++i) e += d[start + (size_t) i] * d[start + (size_t) i];
            if (e / (float) W < 2e-5f) { pt.f0.push_back (0.f); continue; }

            cm[0] = 1.f;
            float run = 0.f;
            for (int tau = 1; tau <= tauMax; ++tau)
            {
                float s = 0.f;
                for (int i = 0; i < W; ++i)
                {
                    const float df = d[start + (size_t) i] - d[start + (size_t) (i + tau)];
                    s += df * df;
                }
                run += s;
                cm[(size_t) tau] = s * (float) tau / std::max (run, 1e-9f);
            }

            int best = -1;
            for (int tau = tauMin; tau < tauMax; ++tau)
            {
                if (cm[(size_t) tau] < 0.2f)
                {
                    while (tau + 1 < tauMax && cm[(size_t) tau + 1] < cm[(size_t) tau]) ++tau;
                    best = tau;
                    break;
                }
            }
            if (best < 1) { pt.f0.push_back (0.f); continue; }

            const float s0 = cm[(size_t) best - 1], s1 = cm[(size_t) best], s2 = cm[(size_t) best + 1];
            const float den = s0 - 2.f * s1 + s2;
            const float shift = std::abs (den) > 1e-9f ? 0.5f * (s0 - s2) / den : 0.f;
            pt.f0.push_back ((float) (dsr / ((double) best + (double) shift)));
        }

        // filtro de mediana para quitar saltos raros
        auto m = pt.f0;
        for (size_t i = 2; i + 2 < pt.f0.size(); ++i)
        {
            if (pt.f0[i] <= 0.f) continue;
            float v[5]; int n = 0;
            for (int j = -2; j <= 2; ++j)
            {
                const float f = pt.f0[(size_t) ((int) i + j)];
                if (f > 0.f) v[n++] = f;
            }
            if (n >= 3) { std::sort (v, v + n); m[i] = v[n / 2]; }
        }
        pt.f0 = m;
        return pt;
    }

    inline int countVoiced (const PitchTrack& pt)
    {
        int c = 0;
        for (auto f : pt.f0) if (f > 0.f) ++c;
        return c;
    }

    // ------------------------------------------------------------------
    // Tonalidad automatica (perfiles de Krumhansl). scaleOut: 0 mayor, 1 menor
    inline bool detectKey (const PitchTrack& pt, int& keyOut, int& scaleOut)
    {
        double h[12] = {};
        double total = 0.0;
        for (auto f : pt.f0)
        {
            if (f <= 0.f) continue;
            const double midi = 69.0 + 12.0 * std::log2 ((double) f / 440.0);
            const int pc = ((int) std::lround (midi) % 12 + 12) % 12;
            h[pc] += 1.0;
            total += 1.0;
        }
        if (total < 20.0) return false;

        static const double maj[12] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
        static const double mnr[12] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

        auto corr = [&] (const double* prof, int r)
        {
            double mx = 0.0, my = 0.0;
            for (int i = 0; i < 12; ++i) { mx += h[(i + r) % 12]; my += prof[i]; }
            mx /= 12.0; my /= 12.0;
            double sxy = 0.0, sxx = 0.0, syy = 0.0;
            for (int i = 0; i < 12; ++i)
            {
                const double dx = h[(i + r) % 12] - mx, dy = prof[i] - my;
                sxy += dx * dy; sxx += dx * dx; syy += dy * dy;
            }
            return sxy / std::sqrt (sxx * syy + 1e-12);
        };

        double best = -2.0;
        for (int r = 0; r < 12; ++r)
            for (int mode = 0; mode < 2; ++mode)
            {
                const double c = corr (mode == 0 ? maj : mnr, r);
                if (c > best) { best = c; keyOut = r; scaleOut = mode; }
            }
        return true;
    }

    // ------------------------------------------------------------------
    inline std::vector<int> buildAllowedNotes (int root, const std::vector<int>& intervals)
    {
        std::vector<int> notes;
        for (int n = 0; n < 128; ++n)
        {
            const int pc = ((n - root) % 12 + 12) % 12;
            if (std::find (intervals.begin(), intervals.end(), pc) != intervals.end())
                notes.push_back (n);
        }
        return notes;
    }

    inline int nearestIndex (const std::vector<int>& notes, float midi)
    {
        int best = 0;
        float bd = 1e9f;
        for (int i = 0; i < (int) notes.size(); ++i)
        {
            const float dd = std::abs ((float) notes[(size_t) i] - midi);
            if (dd < bd) { bd = dd; best = i; }
        }
        return best;
    }

    struct Analysis
    {
        std::vector<int> qIdx;     // indice de la nota de la escala mas cercana (-1 = sin tono)
        std::vector<float> midi;   // nota MIDI real (con decimales)
    };

    inline Analysis analyse (const PitchTrack& pt, const std::vector<int>& notes)
    {
        Analysis a;
        const size_t n = pt.f0.size();
        a.qIdx.assign (n, -1);
        a.midi.assign (n, 0.f);

        for (size_t i = 0; i < n; ++i)
        {
            if (pt.f0[i] <= 0.f) continue;
            const float midi = 69.f + 12.f * std::log2 (pt.f0[i] / 440.f);
            a.midi[i] = midi;
            a.qIdx[i] = nearestIndex (notes, midi);
        }

        const auto src = a.qIdx;
        for (size_t i = 0; i < n; ++i)
        {
            if (src[i] < 0) continue;
            int v[9]; int c = 0;
            for (int j = -4; j <= 4; ++j)
            {
                const int k = (int) i + j;
                if (k >= 0 && k < (int) n && src[(size_t) k] >= 0) v[c++] = src[(size_t) k];
            }
            std::sort (v, v + c);
            a.qIdx[i] = v[c / 2];
        }
        return a;
    }

    // ------------------------------------------------------------------
    // Marcas de tono (un punto por cada ciclo de la voz)
    inline void findMarks (const std::vector<float>& x, const PitchTrack& pt,
                           std::vector<int>& marks, std::vector<int>& periods)
    {
        marks.clear();
        periods.clear();
        const int n = (int) x.size();
        const int unvoicedP = (int) (pt.sr * 0.010);
        const int maxP = (int) (pt.sr * 0.020);

        int pos = 0;
        while (pos < n)
        {
            const int fr = pt.frameAt (pos);
            const float f = fr >= 0 ? pt.f0[(size_t) fr] : 0.f;
            int period = f > 0.f ? (int) (pt.sr / (double) f) : unvoicedP;
            period = std::clamp (period, 24, maxP);

            marks.push_back (pos);
            int next = pos + period;

            if (f > 0.f && next < n)   // ajustar al pico local de la onda
            {
                const int q = period / 4;
                int bestPos = next;
                float bv = -1e9f;
                for (int i = std::max (0, next - q); i <= std::min (n - 1, next + q); ++i)
                    if (x[(size_t) i] > bv) { bv = x[(size_t) i]; bestPos = i; }
                next = bestPos;
            }
            if (next <= pos) next = pos + period;
            pos = next;
        }

        const size_t m = marks.size();
        periods.resize (m);
        for (size_t k = 0; k < m; ++k)
        {
            int p;
            if (m < 2)               p = unvoicedP;
            else if (k == 0)         p = marks[1] - marks[0];
            else if (k + 1 == m)     p = marks[k] - marks[k - 1];
            else                     p = (marks[k + 1] - marks[k - 1]) / 2;
            periods[k] = std::max (16, p);
        }
    }

    // ------------------------------------------------------------------
    struct VoiceSettings
    {
        int steps = 0, octaves = 0;
        float tune = 0.f;          // 0..1 acercar a la escala
        float detuneCents = 0.f;
        float vibCents = 0.f, vibRate = 5.f, vibPhase = 0.f;
        int delaySamples = 0;
    };

    inline VoiceSettings makeSettings (const VoiceDef& def, int idx, float tune, float human, double sr)
    {
        std::mt19937 rng ((unsigned) (1234 + idx * 77));
        std::uniform_real_distribution<float> u (-1.f, 1.f), u01 (0.f, 1.f);

        VoiceSettings s;
        s.steps = def.steps;
        s.octaves = def.octaves;
        s.tune = tune;
        s.detuneCents = human * 18.f * u (rng);
        s.vibCents = human * (6.f + 10.f * u01 (rng));
        s.vibRate = 4.6f + 1.6f * u01 (rng);
        s.vibPhase = 6.2831853f * u01 (rng);
        s.delaySamples = (int) ((double) human * 0.040 * (double) u01 (rng) * sr);
        return s;
    }

    inline double rmsOf (const std::vector<float>& v)
    {
        if (v.empty()) return 0.0;
        double s = 0.0;
        for (auto a : v) s += (double) a * (double) a;
        return std::sqrt (s / (double) v.size());
    }

    // TD-PSOLA: devuelve una voz mono de longitud outLen
    inline std::vector<float> renderVoice (const std::vector<float>& x, const PitchTrack& pt, const Analysis& an,
                                           const std::vector<int>& notes,
                                           const std::vector<int>& marks, const std::vector<int>& periods,
                                           const VoiceSettings& vs, int outLen)
    {
        const int n = (int) x.size();
        std::vector<float> acc ((size_t) outLen, 0.f), nrm ((size_t) outLen, 0.f);
        if (marks.empty()) return acc;

        size_t k = 0;
        double t = (double) marks.front();

        while (t < (double) n)
        {
            while (k + 1 < marks.size() && std::abs ((double) marks[k + 1] - t) <= std::abs ((double) marks[k] - t))
                ++k;

            const int m = marks[k];
            const int P = periods[k];

            double ratio = 1.0;
            const int fr = pt.frameAt (m);
            if (fr >= 0 && pt.f0[(size_t) fr] > 0.f && an.qIdx[(size_t) fr] >= 0)
            {
                const int qi = an.qIdx[(size_t) fr];
                const int ti = std::clamp (qi + vs.steps, 0, (int) notes.size() - 1);
                double semis = (double) (notes[(size_t) ti] - notes[(size_t) qi]) + 12.0 * (double) vs.octaves;
                semis += (double) vs.tune * ((double) notes[(size_t) qi] - (double) an.midi[(size_t) fr]);
                const double tsec = (double) m / pt.sr;
                const double cents = (double) vs.detuneCents
                                   + (double) vs.vibCents * std::sin (2.0 * kPi * (double) vs.vibRate * tsec + (double) vs.vibPhase);
                semis += cents / 100.0;
                ratio = std::pow (2.0, semis / 12.0);
            }
            ratio = std::clamp (ratio, 0.25, 4.0);

            const int dstC = (int) std::lround (t) + vs.delaySamples;
            for (int i = -P; i <= P; ++i)
            {
                const int s = m + i, d = dstC + i;
                if (s < 0 || s >= n || d < 0 || d >= outLen) continue;
                const float w = 0.5f * (1.f + (float) std::cos (kPi * (double) i / (double) P));
                acc[(size_t) d] += x[(size_t) s] * w;
                nrm[(size_t) d] += w;
            }

            t += (double) P / ratio;
        }

        for (size_t i = 0; i < acc.size(); ++i)
            acc[i] /= std::max (nrm[i], 1.0f);

        return acc;
    }
}
