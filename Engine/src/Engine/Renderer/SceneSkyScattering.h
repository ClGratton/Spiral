#pragma once

#include <array>
#include <cstddef>

namespace Engine
{
    inline constexpr size_t kSkyElevationCount = 20;
    inline constexpr size_t kSkyAzimuthCount = 4;

    using SkyRgb = std::array<float, 3>;

    // Clear-sky scattering seen from one altitude under one sun height, in linear
    // Rec.709 per lux of white sunlight above the atmosphere. Rows are sqrt(view
    // height) from the horizon to the zenith, columns are (1 - cos(azimuth from
    // the sun)) / 2. The phase functions are left out, so the terms stay smooth
    // and EvaluateSkyScattering applies them exactly; a term may be negative in
    // one channel (a colour outside Rec.709), their sum is clamped.
    struct SkyScatteringTable
    {
        std::array<SkyRgb, kSkyElevationCount * kSkyAzimuthCount> Rayleigh {};
        std::array<SkyRgb, kSkyElevationCount * kSkyAzimuthCount> Mie {};
        std::array<SkyRgb, kSkyElevationCount * kSkyAzimuthCount> Multiple {};
    };

    // Extinction per metre at sea level, for distance haze. The densities fall
    // with exp(-altitude / scale height).
    struct SkyExtinction
    {
        SkyRgb Rayleigh {};
        SkyRgb Mie {};
    };

    inline constexpr double kSkyRayleighScaleHeightMeters = 8000.0;
    inline constexpr double kSkyMieScaleHeightMeters = 1200.0;

    // What the air and the ground are made of.
    struct SkyAir
    {
        // Preetham's turbidity: 1 is pure air, 3 a clear day, 10 thick haze.
        float Turbidity = 3.0f;
        // Diffuse reflectance of the ground in linear Rec.709, seen below the
        // horizon and in the light it sends back into the air.
        SkyRgb GroundAlbedo { 0.1f, 0.1f, 0.1f };

        bool operator==(const SkyAir&) const = default;
    };

    // Heights are the Y component of the unit direction. The sun must be above
    // the horizon; altitude is clamped to the modelled 100 km shell.
    SkyScatteringTable ComputeSkyScatteringTable(double altitudeMeters, double sunHeight, const SkyAir& air = {});
    SkyRgb EvaluateSkyScattering(const SkyScatteringTable& table, double sunHeight,
        double viewHeight, double cosineToSun);
    // Fraction of the sun's illuminance above the atmosphere that reaches sea level.
    double ComputeSunLuminousTransmittance(double sunHeight, const SkyAir& air = {});
    SkyExtinction GetSkyExtinction(const SkyAir& air = {});
}
