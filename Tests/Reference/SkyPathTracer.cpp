// Independent reference for Tests/src/SkyScatteringTests.cpp. It shares no code
// with the engine: a spectral backward path tracer in a spherical atmosphere, all
// scattering orders, with ground bounce. Not part of the build; the test stores
// its results. To reproduce them:
//   cl /O2 /EHsc /std:c++20 SkyPathTracer.cpp && SkyPathTracer 60000 > table.txt
// Optional second and third arguments: turbidity (3) and ground albedo (0.1).
//
// Inputs: solar spectrum (ASTM G173, W/m2/nm) and ozone cross-section (University
// of Bremen, m2) at 360..830 nm, step 10, as tabulated in the BSD-3-Clause demo of
// E. Bruneton, https://github.com/ebruneton/precomputed_atmospheric_scattering;
// CIE 1931 observer as fitted by Wyman, Sloan, Shirley 2013. Rayleigh, ozone and
// aerosol phase and albedo are Bruneton 2017 (arXiv:1612.04336); the aerosol
// optical depth is Angstrom's formula in Preetham et al. 1999 for the turbidity.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

const double kPi = 3.14159265358979, kGround = 6360e3, kTop = 6460e3, kG = 0.8, kAlbedo = 0.9;
double groundAlbedo = 0.1;
const double kSun[48] = { 1.11776, 1.14259, 1.01249, 1.14716, 1.72765, 1.73054, 1.6887, 1.61253, 1.91198, 2.03474, 2.02042, 2.02212,
    1.93377, 1.95809, 1.91686, 1.8298, 1.8685, 1.8931, 1.85149, 1.8504, 1.8341, 1.8345, 1.8147, 1.78158, 1.7533, 1.6965, 1.68194,
    1.64654, 1.6048, 1.52143, 1.55622, 1.5113, 1.474, 1.4482, 1.41018, 1.36775, 1.34188, 1.31429, 1.28303, 1.26758, 1.2367, 1.2082,
    1.18737, 1.14683, 1.12362, 1.1058, 1.07124, 1.04992 };
const double kOzone[48] = { 1.18e-27, 2.182e-28, 2.818e-28, 6.636e-28, 1.527e-27, 2.763e-27, 5.52e-27, 8.451e-27, 1.582e-26, 2.316e-26,
    3.669e-26, 4.924e-26, 7.752e-26, 9.016e-26, 1.48e-25, 1.602e-25, 2.139e-25, 2.755e-25, 3.091e-25, 3.5e-25, 4.266e-25, 4.672e-25,
    4.398e-25, 4.701e-25, 5.019e-25, 4.305e-25, 3.74e-25, 3.215e-25, 2.662e-25, 2.238e-25, 1.852e-25, 1.473e-25, 1.209e-25, 9.423e-26,
    7.455e-26, 6.566e-26, 5.105e-26, 4.15e-26, 4.228e-26, 3.237e-26, 2.451e-26, 2.801e-26, 2.534e-26, 1.624e-26, 1.465e-26, 2.078e-26,
    1.383e-26, 7.105e-27 };

struct Vec { double x, y, z; };
Vec operator+(Vec a, Vec b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
Vec operator*(Vec a, double s) { return { a.x * s, a.y * s, a.z * s }; }
double Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double Length(Vec a) { return std::sqrt(Dot(a, a)); }
Vec Normalize(Vec a) { return a * (1 / Length(a)); }
struct Random { std::mt19937_64 Engine; double operator()() { return static_cast<double>(Engine() >> 11) * 0x1.0p-53; } };
struct Triple { double Rayleigh, Mie, Ozone; };

double Sample(const double* table, double nm)
{
    const double x = (nm - 360) / 10;
    const int i = static_cast<int>(x);
    return table[i] * (1 - x + i) + table[i + 1] * (x - i);
}
std::array<double, 3> Observer(double w)
{
    const auto g = [w](double m, double a, double b) { const double t = (w - m) * (w < m ? a : b); return std::exp(-0.5 * t * t); };
    return { 0.362 * g(442, 0.0624, 0.0374) + 1.056 * g(599.8, 0.0264, 0.0323) - 0.065 * g(501.1, 0.0490, 0.0382),
        0.821 * g(568.8, 0.0213, 0.0247) + 0.286 * g(530.9, 0.0613, 0.0322), 1.217 * g(437, 0.0845, 0.0278) + 0.681 * g(459, 0.0385, 0.0725) };
}
Triple Coefficients(double nm, double turbidity)
{
    const double um = nm / 1000;
    return { 1.24062e-6 * std::pow(um, -4), (0.04608365822050 * turbidity - 0.04586025928522) * std::pow(um, -1.3) / 1200,
        Sample(kOzone, nm) * 300 * 2.687e20 / 15000 };
}
std::array<double, 3> Rgb(double X, double Y, double Z)
{
    return { 3.2406 * X - 1.5372 * Y - 0.4986 * Z, -0.9689 * X + 1.8758 * Y + 0.0415 * Z, 0.0557 * X - 0.2040 * Y + 1.0570 * Z };
}
Triple Density(double h)
{
    h = std::max(h, 0.0);
    return { std::exp(-h / 8000), std::exp(-h / 1200), std::max(0.0, 1 - std::abs(h - 25000) / 15000) };
}
double OpticalDepth(const Triple& c, Vec p, Vec d)
{
    const double r = Length(p), b = Dot(p, d);
    if (b < 0 && b * b - r * r + kGround * kGround > 0)
        return 1e9;
    const double length = -b + std::sqrt(b * b - r * r + kTop * kTop);
    double sum = 0, previous = 0;
    for (int i = 1; i <= 48; ++i)
    {
        const double t = length * i * i / (48.0 * 48.0);
        const Triple e = Density(Length(p + d * (0.5 * (t + previous))) - kGround);
        sum += (c.Rayleigh * e.Rayleigh + c.Mie * e.Mie + c.Ozone * e.Ozone) * (t - previous);
        previous = t;
    }
    return sum;
}
Vec Deflect(Vec d, double cosine, double angle)
{
    const Vec a = std::abs(d.y) < 0.9 ? Vec { 0, 1, 0 } : Vec { 1, 0, 0 };
    const Vec u = Normalize({ a.y * d.z - a.z * d.y, a.z * d.x - a.x * d.z, a.x * d.y - a.y * d.x });
    const Vec v { d.y * u.z - d.z * u.y, d.z * u.x - d.x * u.z, d.x * u.y - d.y * u.x };
    const double s = std::sqrt(std::max(0.0, 1 - cosine * cosine));
    return Normalize(d * cosine + u * (s * std::cos(angle)) + v * (s * std::sin(angle)));
}
double RayleighPhase(double c) { return 3 / (16 * kPi) * (1 + c * c); }
double MiePhase(double c) { return 3 / (8 * kPi) * (1 - kG * kG) * (1 + c * c) / ((2 + kG * kG) * std::pow(1 + kG * kG - 2 * kG * c, 1.5)); }

// Light arriving along -d per unit of sunlight above the atmosphere. A finite
// distance puts a black object there, which leaves the haze in front of it.
double Trace(const Triple& c, Vec p, Vec d, Vec sun, double distance, Random& random)
{
    double light = 0, weight = 1, left = distance;
    for (;;)
    {
        bool bounced = false;
        while (!bounced)
        {
            const double r = Length(p), h = r - kGround, segment = std::max(400.0, h * 0.4), low = std::max(0.0, h - segment);
            const double most = c.Rayleigh * std::exp(-low / 8000) + c.Mie * std::exp(-low / 1200) + (h + segment > 10000 ? c.Ozone : 0);
            const double flight = -std::log(1 - random()) / most, step = std::min(flight, segment);
            const double b = Dot(p, d), root = b * b - r * r + kGround * kGround;
            if (b < 0 && root > 0 && -b - std::sqrt(root) <= step)
            {
                const double hit = -b - std::sqrt(root);
                if (hit > left)
                    return light;
                const Vec n = Normalize(p + d * hit);
                p = n * (kGround + 0.01);
                if (Dot(n, sun) > 0)
                    light += weight * groundAlbedo / kPi * Dot(n, sun) * std::exp(-OpticalDepth(c, p, sun));
                weight *= groundAlbedo;
                d = Deflect(n, std::sqrt(1 - random()), 2 * kPi * random());
                bounced = true;
                continue;
            }
            if (step > left)
                return light;
            left -= step;
            p = p + d * step;
            if (Length(p) > kTop)
                return light;
            if (flight >= segment)
                continue;
            const Triple e = Density(Length(p) - kGround);
            const double air = c.Rayleigh * e.Rayleigh, aerosol = c.Mie * e.Mie, total = air + aerosol + c.Ozone * e.Ozone;
            if (random() * most > total)
                continue;
            const double scattering = air + aerosol * kAlbedo, toSun = Dot(d, sun);
            weight *= scattering / total;
            light += weight * (air * RayleighPhase(toSun) + aerosol * kAlbedo * MiePhase(toSun)) / scattering * std::exp(-OpticalDepth(c, p, sun));
            double q = 0;
            if (random() * scattering < air)
                do q = 2 * random() - 1; while (random() * 2 > 1 + q * q);
            else
                do
                {
                    const double u = (1 - kG * kG) / (1 - kG + 2 * kG * random());
                    q = (1 + kG * kG - u * u) / (2 * kG);
                } while (random() * 2 > 1 + q * q);
            d = Deflect(d, q, 2 * kPi * random());
            bounced = true;
        }
        left = 1e30;
        if (weight < 0.2)
        {
            if (random() > 0.5)
                return light;
            weight *= 2;
        }
    }
}

int main(int argc, char** argv)
{
    const long paths = argc > 1 ? std::atol(argv[1]) : 60000;
    const double turbidity = argc > 2 ? std::atof(argv[2]) : 3;
    groundAlbedo = argc > 3 ? std::atof(argv[3]) : 0.1;
    struct Case { double Sun, Elevation, Azimuth, Distance; bool Irradiance; };
    std::vector<Case> cases;
    for (const double sun : { 5.0, 10.0, 20.0, 30.0, 45.0, 60.0, 75.0 })
    {
        cases.push_back({ sun, 0, 0, 1e30, true });
        for (const auto& [elevation, azimuth] : { std::pair { 0.0, 45.0 }, { 0.0, 90.0 }, { 0.0, 135.0 }, { 0.0, 180.0 }, { 2.0, 90.0 },
                 { 5.0, 60.0 }, { 10.0, 90.0 }, { 20.0, 120.0 }, { 30.0, 180.0 }, { 50.0, 45.0 }, { 90.0, 0.0 } })
            cases.push_back({ sun, elevation, azimuth, 1e30, false });
        if (sun == 10 || sun == 45)
            for (const double distance : { 1000.0, 5000.0, 20000.0 })
                cases.push_back({ sun, 0, 90, distance, false });
    }
    constexpr int waves = 20;
    std::vector<std::array<double, waves>> result(cases.size());
    std::atomic<int> next { 0 };
    std::vector<std::thread> workers;
    for (int k = 0; k < 8; ++k)
        workers.emplace_back([&]
        {
            for (int job; (job = next++) < static_cast<int>(cases.size()) * waves;)
            {
                const Case& c = cases[static_cast<size_t>(job / waves)];
                const Triple matter = Coefficients(390 + 20 * (job % waves), turbidity);
                Random random { std::mt19937_64(static_cast<unsigned long long>(job) * 7919 + 1) };
                const double rad = kPi / 180, s = c.Sun * rad, e = c.Elevation * rad, a = c.Azimuth * rad;
                double sum = 0;
                for (long i = 0; i < paths; ++i)
                {
                    Vec d { std::cos(e) * std::cos(a), std::sin(e), std::cos(e) * std::sin(a) };
                    if (c.Irradiance)
                        d = Deflect({ 0, 1, 0 }, std::sqrt(1 - random()), 2 * kPi * random());
                    sum += Trace(matter, { 0, kGround + 2, 0 }, d, { std::cos(s), std::sin(s), 0 }, c.Distance, random);
                }
                result[static_cast<size_t>(job / waves)][static_cast<size_t>(job % waves)] = sum / paths * (c.Irradiance ? kPi : 1);
            }
        });
    for (std::thread& worker : workers)
        worker.join();

    // Rec.709 with the unscattered sun as white, per lux above the atmosphere.
    const auto toRgb = [](const auto& spectrum)
    {
        double X = 0, Y = 0, Z = 0, white[3] {};
        for (int w = 0; w < waves; ++w)
        {
            const auto observer = Observer(390 + 20 * w);
            const double sun = Sample(kSun, 390 + 20 * w);
            X += observer[0] * sun * spectrum(w); Y += observer[1] * sun * spectrum(w); Z += observer[2] * sun * spectrum(w);
            for (int i = 0; i < 3; ++i)
                white[i] += observer[static_cast<size_t>(i)] * sun;
        }
        auto rgb = Rgb(X, Y, Z);
        const auto sunRgb = Rgb(white[0], white[1], white[2]);
        for (size_t i = 0; i < 3; ++i)
            rgb[i] /= sunRgb[i];
        return rgb;
    };
    for (size_t i = 0; i < cases.size(); ++i)
    {
        const Case& c = cases[i];
        const auto rgb = toRgb([&](int w) { return result[i][static_cast<size_t>(w)]; });
        std::printf("{ %g, %g, %g, %g, %s, { %.5g, %.5g, %.5g } },\n", c.Sun, c.Elevation, c.Azimuth, c.Distance > 1e29 ? 0 : c.Distance,
            c.Irradiance ? "true" : "false", rgb[0], rgb[1], rgb[2]);
        if (c.Irradiance)
        {
            const double s = c.Sun * kPi / 180;
            const auto direct = toRgb([&](int w) { return std::exp(-OpticalDepth(Coefficients(390 + 20 * w, turbidity), { 0, kGround + 2, 0 }, { std::cos(s), std::sin(s), 0 })); });
            std::printf("// direct sun %g: %.5g\n", c.Sun, 0.2126 * direct[0] + 0.7152 * direct[1] + 0.0722 * direct[2]);
        }
    }
}
