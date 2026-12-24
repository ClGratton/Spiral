#include "Engine/Renderer/SceneSkyScattering.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <numbers>
#include <vector>

// Clear-sky scattering after S. Hillaire, "A Scalable and Production Ready Sky
// and Atmosphere Rendering Technique", EGSR 2020: ray-marched single scattering
// plus an isotropic closed-form sum of the higher orders. Two changes:
// - The sky table keeps the phase functions out, as in E. Bruneton, F. Neyret,
//   "Precomputed Atmospheric Scattering", EGSR 2008, so it is small enough for a
//   constant buffer and needs no texture.
// - Aerosol forward scattering is partly counted as unscattered light
//   (delta scaling: J. Joseph et al. 1976, T. Nakajima, M. Tanaka 1988), because
//   the isotropic sum alone loses it.
namespace Engine
{
    namespace
    {
        constexpr double kPi = std::numbers::pi;
        constexpr double kGroundRadius = 6360000.0;
        constexpr double kTopRadius = 6460000.0;
        constexpr size_t kChannels = 3;
        using Spectrum = std::array<double, kChannels>;

        // The atmosphere is solved at 610, 550 and 450 nm. Rayleigh, ozone (300
        // Dobson units, 25 +- 15 km), aerosol phase and albedo are the Earth
        // values of Bruneton 2017 (arXiv:1612.04336). The aerosol amount is
        // Angstrom's formula as given by A. Preetham et al. 1999: vertical optical
        // depth (0.04608 T - 0.04586) * micrometres^-1.3 at turbidity T. kMie is
        // turbidity 3, a depth of 0.20 at 550 nm.
        constexpr Spectrum kRayleigh { 8.96024e-6, 1.355776e-5, 3.025441e-5 };
        constexpr Spectrum kMie { 1.463923e-4, 1.674849e-4, 2.174056e-4 };
        constexpr Spectrum kOzone { 2.313507e-6, 1.880900e-6, 1.244618e-7 };
        constexpr double kMieAlbedo = 0.9;
        constexpr double kMieAsymmetry = 0.8;

        // Forward fraction of aerosol scattering treated as unscattered light:
        // g * g for everything but single aerosol scattering, whose glow would
        // then stay too narrow; 0.2 there matches the path-traced reference.
        constexpr double kForward = kMieAsymmetry * kMieAsymmetry;
        constexpr double kGlowForward = 0.2;

        // Radiance at the three wavelengths, relative to the sun's, to linear
        // Rec.709 with the sun as white: the solar spectrum times the CIE 1931
        // observer integrated against the quadratic through the wavelengths.
        constexpr double kToRgb[3][kChannels] {
            { 1.48215, -0.50660, 0.02445 },
            { -0.09634, 1.09842, -0.00208 },
            { -0.01432, -0.08244, 1.09676 }
        };

        constexpr size_t kColumnRows = 32;
        constexpr size_t kColumnColumns = 64;
        constexpr size_t kMultipleRows = 16;
        constexpr size_t kMultipleColumns = 24;
        constexpr int kSkySteps = 20;
        constexpr int kZenithSamples = 8;
        constexpr int kAzimuthSamples = 4;
        // The second pass matters over bright ground; two more change the default sky by under 2 percent.
        constexpr int kGatherPasses = 2;

        SkyRgb ToRgb(const Spectrum& value)
        {
            SkyRgb rgb;
            for (size_t c = 0; c < 3; ++c)
                rgb[c] = static_cast<float>(kToRgb[c][0] * value[0]
                    + kToRgb[c][1] * value[1] + kToRgb[c][2] * value[2]);
            return rgb;
        }

        // Air, aerosol and ozone: relative densities at a point, or their
        // integral along a ray in metres.
        struct Matter
        {
            double Rayleigh = 0.0;
            double Mie = 0.0;
            double Ozone = 0.0;
        };

        Matter Density(double radius)
        {
            const double altitude = std::max(radius - kGroundRadius, 0.0);
            return { std::exp(-altitude / kSkyRayleighScaleHeightMeters),
                std::exp(-altitude / kSkyMieScaleHeightMeters),
                std::max(0.0, 1.0 - std::abs(altitude - 25000.0) / 15000.0) };
        }

        double RadiusAlong(double radius, double height, double distance)
        {
            return std::sqrt(radius * radius + distance * distance
                + 2.0 * radius * height * distance);
        }

        double DistanceToTop(double radius, double height)
        {
            return -radius * height + std::sqrt(std::max(0.0,
                radius * radius * (height * height - 1.0) + kTopRadius * kTopRadius));
        }

        bool HitsGround(double radius, double height)
        {
            return height < 0.0 && radius * radius * (height * height - 1.0)
                + kGroundRadius * kGroundRadius >= 0.0;
        }

        // Midpoint steps that grow with the square of the distance.
        template<typename Visit>
        void March(double length, int steps, Visit visit)
        {
            double previous = 0.0;
            for (int step = 1; step <= steps; ++step)
            {
                const double u = static_cast<double>(step) / steps;
                const double next = length * u * u;
                visit(0.5 * (previous + next), next - previous);
                previous = next;
            }
        }

        Matter Integrate(double radius, double height, double length, int steps)
        {
            Matter total;
            March(length, steps, [&](double distance, double span)
            {
                const Matter density = Density(RadiusAlong(radius, height, distance));
                total.Rayleigh += density.Rayleigh * span;
                total.Mie += density.Mie * span;
                total.Ozone += density.Ozone * span;
            });
            return total;
        }

        // Bilinear weights of a table cell; x and y are in [0, 1].
        struct Cell
        {
            size_t Index = 0;
            size_t Stride = 0;
            double Weights[4] {};

            Cell(double x, double y, size_t rows, size_t columns)
            {
                x = std::clamp(x, 0.0, 1.0) * static_cast<double>(rows - 1);
                y = std::clamp(y, 0.0, 1.0) * static_cast<double>(columns - 1);
                const size_t row = std::min(static_cast<size_t>(x), rows - 2);
                const size_t column = std::min(static_cast<size_t>(y), columns - 2);
                const double a = x - static_cast<double>(row);
                const double b = y - static_cast<double>(column);
                Index = row * columns + column;
                Stride = columns;
                Weights[0] = (1.0 - a) * (1.0 - b);
                Weights[1] = (1.0 - a) * b;
                Weights[2] = a * (1.0 - b);
                Weights[3] = a * b;
            }

            template<typename Read>
            double Sample(Read read) const
            {
                return read(Index) * Weights[0] + read(Index + 1) * Weights[1]
                    + read(Index + Stride) * Weights[2] + read(Index + Stride + 1) * Weights[3];
            }
        };

        double RayleighPhase(double cosine)
        {
            return 3.0 / (16.0 * kPi) * (1.0 + cosine * cosine);
        }

        // Cornette-Shanks.
        double MiePhase(double cosine)
        {
            constexpr double g2 = kMieAsymmetry * kMieAsymmetry;
            const double q = 1.0 + g2 - 2.0 * kMieAsymmetry * cosine;
            return 3.0 / (8.0 * kPi) * (1.0 - g2) * (1.0 + cosine * cosine)
                / ((2.0 + g2) * q * std::sqrt(q));
        }

        // What is left of the aerosol phase function without its forward part.
        double TruncatedMiePhase(double cosine)
        {
            constexpr double g = (kMieAsymmetry - kForward) / (1.0 - kForward);
            const double q = 1.0 + g * g - 2.0 * g * cosine;
            return (1.0 - g * g) / (4.0 * kPi * q * std::sqrt(q));
        }

        // Everything that does not depend on the sun or the camera, built once per air.
        class Atmosphere
        {
        public:
            explicit Atmosphere(const SkyAir& air)
                : m_Air(air)
                , m_Ground { air.GroundAlbedo[0], air.GroundAlbedo[1], air.GroundAlbedo[2] }
                , m_Columns(Columns())
                , m_Multiple(kMultipleRows * kMultipleColumns)
            {
                const double aerosol = (0.04608 * air.Turbidity - 0.04586) / (0.04608 * 3.0 - 0.04586);
                for (size_t c = 0; c < kChannels; ++c)
                    m_Mie[c] = kMie[c] * aerosol;
                BuildMultiple();
            }

            const SkyAir& Air() const { return m_Air; }
            const Spectrum& Mie() const { return m_Mie; }

            double Extinction(const Matter& matter, size_t channel, double forward) const
            {
                return kRayleigh[channel] * matter.Rayleigh
                    + m_Mie[channel] * (1.0 - kMieAlbedo * forward) * matter.Mie
                    + kOzone[channel] * matter.Ozone;
            }

            // Matter between a point and the sun; false behind the ground.
            bool SunColumn(double radius, double sunHeight, Matter& out) const
            {
                if (HitsGround(radius, sunHeight))
                    return false;
                const double rho = std::sqrt(std::max(0.0,
                    radius * radius - kGroundRadius * kGroundRadius));
                const double nearest = kTopRadius - radius;
                const Cell cell(rho / Horizon(),
                    (DistanceToTop(radius, sunHeight) - nearest) / (rho + Horizon() - nearest),
                    kColumnRows, kColumnColumns);
                out.Rayleigh = cell.Sample([&](size_t i) { return m_Columns[i].Rayleigh; });
                out.Mie = cell.Sample([&](size_t i) { return m_Columns[i].Mie; });
                out.Ozone = cell.Sample([&](size_t i) { return m_Columns[i].Ozone; });
                return true;
            }

            Spectrum Multiple(double radius, double sunHeight) const
            {
                const Cell cell(std::sqrt((radius - kGroundRadius) / (kTopRadius - kGroundRadius)),
                    0.5 + 0.5 * std::copysign(std::sqrt(std::abs(sunHeight)), sunHeight),
                    kMultipleRows, kMultipleColumns);
                Spectrum out;
                for (size_t c = 0; c < kChannels; ++c)
                    out[c] = cell.Sample([&](size_t i) { return m_Multiple[i][c]; });
                return out;
            }

        private:
            static double Horizon()
            {
                static const double value = std::sqrt(kTopRadius * kTopRadius
                    - kGroundRadius * kGroundRadius);
                return value;
            }

            // Relative densities only, so every air shares them.
            static const std::vector<Matter>& Columns()
            {
                static const std::vector<Matter> columns = BuildColumns();
                return columns;
            }

            static std::vector<Matter> BuildColumns()
            {
                std::vector<Matter> columns(kColumnRows * kColumnColumns);
                for (size_t row = 0; row < kColumnRows; ++row)
                    for (size_t column = 0; column < kColumnColumns; ++column)
                    {
                        const double rho = Horizon() * static_cast<double>(row) / (kColumnRows - 1);
                        const double radius = std::sqrt(rho * rho + kGroundRadius * kGroundRadius);
                        const double nearest = kTopRadius - radius;
                        const double distance = nearest + (rho + Horizon() - nearest)
                            * static_cast<double>(column) / (kColumnColumns - 1);
                        const double height = distance > 0.0
                            ? std::clamp((Horizon() * Horizon() - rho * rho - distance * distance)
                                / (2.0 * radius * distance), -1.0, 1.0)
                            : 1.0;
                        columns[row * kColumnColumns + column] = Integrate(radius, height, distance, 40);
                    }
                return columns;
            }

            // Light scattered twice or more, assumed isotropic. The first guess is
            // Hillaire's closed form: the second order divided by one minus the share
            // that each further order keeps. It takes the light around a point as
            // uniform, which loses the blue that the still sunlit upper air sends
            // down to the horizon at a low sun, so each pass then gathers the higher
            // orders from the table itself.
            void BuildMultiple()
            {
                std::vector<Spectrum> second(m_Multiple.size());
                for (int pass = 0; pass <= kGatherPasses; ++pass)
                {
                    std::vector<Spectrum> next(m_Multiple.size());
                    for (size_t index = 0; index < next.size(); ++index)
                    {
                        const double x = static_cast<double>(index / kMultipleColumns) / (kMultipleRows - 1);
                        const double radius = kGroundRadius + std::clamp(
                            x * x * (kTopRadius - kGroundRadius), 1.0, kTopRadius - kGroundRadius - 1.0);
                        const double y = 2.0 * static_cast<double>(index % kMultipleColumns) / (kMultipleColumns - 1) - 1.0;
                        const double sunHeight = std::copysign(y * y, y);
                        Spectrum gathered {};
                        for (int zenith = 0; zenith < kZenithSamples; ++zenith)
                            for (int azimuth = 0; azimuth < kAzimuthSamples; ++azimuth)
                            {
                                const double height = -1.0 + 2.0 * (zenith + 0.5) / kZenithSamples;
                                const double toSun = height * sunHeight
                                    + std::sqrt((1.0 - height * height) * (1.0 - sunHeight * sunHeight))
                                        * std::cos(kPi * (azimuth + 0.5) / kAzimuthSamples);
                                if (pass == 0)
                                    AddSecondOrder(radius, height, sunHeight, toSun, second[index], gathered);
                                else
                                    AddHigherOrders(radius, height, sunHeight, toSun, gathered);
                            }
                        constexpr double weight = 1.0 / (kZenithSamples * kAzimuthSamples);
                        for (size_t c = 0; c < kChannels; ++c)
                            next[index][c] = pass == 0
                                ? second[index][c] * weight / (1.0 - gathered[c] * weight)
                                : (second[index][c] + gathered[c]) * weight;
                    }
                    m_Multiple = std::move(next);
                }
            }

            static double PathLength(double radius, double height)
            {
                return HitsGround(radius, height)
                    ? -radius * height - std::sqrt(radius * radius * (height * height - 1.0)
                        + kGroundRadius * kGroundRadius)
                    : DistanceToTop(radius, height);
            }

            // Direct sunlight that flat ground sends back up.
            Spectrum SunBounce(double groundSun) const
            {
                Spectrum bounce {};
                Matter sun;
                if (groundSun > 0.0 && SunColumn(kGroundRadius + 1.0, groundSun, sun))
                    for (size_t c = 0; c < kChannels; ++c)
                        bounce[c] = std::exp(-Extinction(sun, c, kForward)) * groundSun * m_Ground[c] / kPi;
                return bounce;
            }

            void AddHigherOrders(double radius, double height, double sunHeight, double toSun,
                Spectrum& gathered) const
            {
                Spectrum view { 1.0, 1.0, 1.0 };
                const double length = PathLength(radius, height);
                March(length, 16, [&](double distance, double span)
                {
                    const double local = RadiusAlong(radius, height, distance);
                    const Matter density = Density(local);
                    const Spectrum light = Multiple(local, (radius * sunHeight + distance * toSun) / local);
                    for (size_t c = 0; c < kChannels; ++c)
                    {
                        const double extinction = Extinction(density, c, kForward);
                        const double step = std::exp(-extinction * span);
                        gathered[c] += view[c] * (1.0 - step) / extinction * light[c]
                            * (kRayleigh[c] * density.Rayleigh + m_Mie[c] * kMieAlbedo * (1.0 - kForward) * density.Mie);
                        view[c] *= step;
                    }
                });
                if (!HitsGround(radius, height))
                    return;
                // The ground also returns skylight. For ground radiance L and a uniform
                // sky S, the mean over all directions is M = (S + L) / 2, and
                // L = bounce + albedo * S; the skylight share is L - bounce.
                const double groundSun = (radius * sunHeight + length * toSun) / kGroundRadius;
                const Spectrum mean = Multiple(kGroundRadius + 1.0, groundSun);
                const Spectrum bounce = SunBounce(groundSun);
                for (size_t c = 0; c < kChannels; ++c)
                    gathered[c] += view[c] * std::max(0.0, 2.0 * mean[c] - bounce[c])
                        * m_Ground[c] / (1.0 + m_Ground[c]);
            }

            void AddSecondOrder(double radius, double height, double sunHeight, double toSun,
                Spectrum& second, Spectrum& kept) const
            {
                const bool ground = HitsGround(radius, height);
                const double length = PathLength(radius, height);
                const double rayleighPhase = RayleighPhase(toSun);
                const double miePhase = TruncatedMiePhase(toSun);
                Spectrum view { 1.0, 1.0, 1.0 };
                March(length, 20, [&](double distance, double span)
                {
                    const double local = RadiusAlong(radius, height, distance);
                    const Matter density = Density(local);
                    Matter sun;
                    const bool lit = SunColumn(local, (radius * sunHeight + distance * toSun) / local, sun);
                    for (size_t c = 0; c < kChannels; ++c)
                    {
                        const double extinction = Extinction(density, c, kForward);
                        const double step = std::exp(-extinction * span);
                        const double reach = view[c] * (1.0 - step) / extinction;
                        view[c] *= step;
                        const double rayleigh = kRayleigh[c] * density.Rayleigh;
                        const double mie = m_Mie[c] * kMieAlbedo * (1.0 - kForward) * density.Mie;
                        kept[c] += reach * (rayleigh + mie);
                        if (lit)
                            second[c] += reach * std::exp(-Extinction(sun, c, kForward))
                                * (rayleigh * rayleighPhase + mie * miePhase);
                    }
                });
                if (!ground)
                    return;
                const Spectrum bounce = SunBounce((radius * sunHeight + length * toSun) / kGroundRadius);
                for (size_t c = 0; c < kChannels; ++c)
                    second[c] += view[c] * bounce[c];
            }

            SkyAir m_Air;
            Spectrum m_Mie {};
            Spectrum m_Ground {};
            const std::vector<Matter>& m_Columns;
            std::vector<Spectrum> m_Multiple;
        };

        // Every caller uses the current settings, so one solved air is enough.
        std::shared_ptr<const Atmosphere> GetAtmosphere(const SkyAir& air)
        {
            static std::mutex mutex;
            static std::shared_ptr<const Atmosphere> current;
            const std::scoped_lock lock(mutex);
            if (!current || current->Air() != air)
                current = std::make_shared<const Atmosphere>(air);
            return current;
        }
    }

    SkyScatteringTable ComputeSkyScatteringTable(double altitudeMeters, double sunHeight, const SkyAir& air)
    {
        const std::shared_ptr<const Atmosphere> solved = GetAtmosphere(air);
        const Atmosphere& atmosphere = *solved;
        // One metre keeps the horizontal ray clear of the ground sphere.
        const double radius = kGroundRadius + std::clamp(altitudeMeters, 1.0,
            kTopRadius - kGroundRadius - 1.0);
        SkyScatteringTable table;
        for (size_t row = 0; row < kSkyElevationCount; ++row)
        {
            const double v = static_cast<double>(row) / (kSkyElevationCount - 1);
            const double height = v * v;
            const double across = std::sqrt((1.0 - height * height)
                * std::max(0.0, 1.0 - sunHeight * sunHeight));
            std::array<Spectrum, kSkyAzimuthCount> rayleigh {};
            std::array<Spectrum, kSkyAzimuthCount> mie {};
            std::array<Spectrum, kSkyAzimuthCount> multiple {};
            Spectrum view { 1.0, 1.0, 1.0 };
            Spectrum glowView { 1.0, 1.0, 1.0 };
            March(DistanceToTop(radius, height), kSkySteps, [&](double distance, double span)
            {
                const double local = RadiusAlong(radius, height, distance);
                const Matter density = Density(local);
                Spectrum reach;
                Spectrum glowReach;
                for (size_t c = 0; c < kChannels; ++c)
                {
                    const double extinction = atmosphere.Extinction(density, c, kForward);
                    const double step = std::exp(-extinction * span);
                    reach[c] = view[c] * (1.0 - step) / extinction;
                    view[c] *= step;
                    const double glowExtinction = atmosphere.Extinction(density, c, kGlowForward);
                    const double glowStep = std::exp(-glowExtinction * span);
                    glowReach[c] = glowView[c] * (1.0 - glowStep) / glowExtinction;
                    glowView[c] *= glowStep;
                }
                for (size_t column = 0; column < kSkyAzimuthCount; ++column)
                {
                    const double cosine = 1.0 - 2.0 * static_cast<double>(column) / (kSkyAzimuthCount - 1);
                    const double toSun = height * sunHeight + across * cosine;
                    const double localSun = (radius * sunHeight + distance * toSun) / local;
                    const Spectrum higher = atmosphere.Multiple(local, localSun);
                    Matter sun;
                    const bool lit = atmosphere.SunColumn(local, localSun, sun);
                    for (size_t c = 0; c < kChannels; ++c)
                    {
                        const double molecules = kRayleigh[c] * density.Rayleigh;
                        const double aerosol = atmosphere.Mie()[c] * kMieAlbedo * density.Mie;
                        multiple[column][c] += reach[c] * higher[c] * (molecules + aerosol * (1.0 - kForward));
                        if (!lit)
                            continue;
                        rayleigh[column][c] += reach[c] * molecules * std::exp(-atmosphere.Extinction(sun, c, kForward));
                        mie[column][c] += glowReach[c] * aerosol * std::exp(-atmosphere.Extinction(sun, c, kGlowForward));
                    }
                }
            });
            for (size_t column = 0; column < kSkyAzimuthCount; ++column)
            {
                const size_t index = row * kSkyAzimuthCount + column;
                table.Rayleigh[index] = ToRgb(rayleigh[column]);
                table.Mie[index] = ToRgb(mie[column]);
                table.Multiple[index] = ToRgb(multiple[column]);
            }
        }
        return table;
    }

    SkyRgb EvaluateSkyScattering(const SkyScatteringTable& table, double sunHeight,
        double viewHeight, double cosineToSun)
    {
        viewHeight = std::clamp(viewHeight, 0.0, 1.0);
        const double across = std::sqrt((1.0 - viewHeight * viewHeight)
            * std::max(0.0, 1.0 - sunHeight * sunHeight));
        const double cosine = across > 1.0e-6
            ? std::clamp((cosineToSun - viewHeight * sunHeight) / across, -1.0, 1.0) : 0.0;
        const Cell cell(std::sqrt(viewHeight), 0.5 - 0.5 * cosine, kSkyElevationCount, kSkyAzimuthCount);
        const double rayleighPhase = RayleighPhase(cosineToSun);
        const double miePhase = MiePhase(cosineToSun);
        SkyRgb out;
        for (size_t c = 0; c < 3; ++c)
            out[c] = static_cast<float>(std::max(0.0, cell.Sample([&](size_t i)
            {
                return table.Rayleigh[i][c] * rayleighPhase + table.Mie[i][c] * miePhase + table.Multiple[i][c];
            })));
        return out;
    }

    double ComputeSunLuminousTransmittance(double sunHeight, const SkyAir& air)
    {
        const std::shared_ptr<const Atmosphere> atmosphere = GetAtmosphere(air);
        Matter sun;
        if (!atmosphere->SunColumn(kGroundRadius + 1.0, std::max(sunHeight, 0.0), sun))
            return 0.0;
        Spectrum through;
        for (size_t c = 0; c < kChannels; ++c)
            through[c] = std::exp(-atmosphere->Extinction(sun, c, 0.0));
        const SkyRgb rgb = ToRgb(through);
        return std::clamp(0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2], 0.0, 1.0);
    }

    SkyExtinction GetSkyExtinction(const SkyAir& air)
    {
        return { ToRgb(kRayleigh), ToRgb(GetAtmosphere(air)->Mie()) };
    }
}
