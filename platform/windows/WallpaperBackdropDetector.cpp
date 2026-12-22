#include "WallpaperBackdropDetector.h"

#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace yuki::windows
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr UINT kSampleWidth  = 32U;
constexpr UINT kSampleHeight = 18U;
}  // namespace

float ComputeBgraLuminance(const std::uint8_t *bgraPixels,
                           std::size_t         pixelCount) noexcept
{
    if (bgraPixels == nullptr || pixelCount == 0U)
        return 0.0f;

    double sum = 0.0;
    for (std::size_t i = 0U; i < pixelCount; ++i)
    {
        const std::uint8_t *px = bgraPixels + i * 4U;
        const double        b  = static_cast<double>(px[0]);
        const double        g  = static_cast<double>(px[1]);
        const double        r  = static_cast<double>(px[2]);
        sum += (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255.0;
    }

    const double avg = sum / static_cast<double>(pixelCount);
    if (!std::isfinite(avg))
        return 0.0f;
    return static_cast<float>(std::clamp(avg, 0.0, 1.0));
}

bool IsLightBackdropLuminance(float luminance) noexcept
{
    return std::isfinite(luminance) &&
           luminance >= kLightBackdropLuminanceThreshold;
}

WallpaperBackdropSample DetectDesktopWallpaperBackdrop() noexcept
{
    std::array<wchar_t, 1024> pathBuf{};
    const bool hasWallpaperPath =
        SystemParametersInfoW(SPI_GETDESKWALLPAPER,
                              static_cast<UINT>(pathBuf.size()),
                              pathBuf.data(),
                              0) != FALSE &&
        pathBuf[0] != L'\0';

    if (hasWallpaperPath &&
        GetFileAttributesW(pathBuf.data()) != INVALID_FILE_ATTRIBUTES)
    {
        ComPtr<IWICImagingFactory> wicFactory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory,
                                      nullptr,
                                      CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(wicFactory.GetAddressOf()));
        if (SUCCEEDED(hr) && wicFactory)
        {
            ComPtr<IWICBitmapDecoder> decoder;
            hr = wicFactory->CreateDecoderFromFilename(
                pathBuf.data(),
                nullptr,
                GENERIC_READ,
                WICDecodeMetadataCacheOnDemand,
                decoder.GetAddressOf());
            if (SUCCEEDED(hr) && decoder)
            {
                ComPtr<IWICBitmapFrameDecode> frame;
                hr = decoder->GetFrame(0U, frame.GetAddressOf());
                if (SUCCEEDED(hr) && frame)
                {
                    ComPtr<IWICBitmapScaler> scaler;
                    hr = wicFactory->CreateBitmapScaler(scaler.GetAddressOf());
                    if (SUCCEEDED(hr) && scaler &&
                        SUCCEEDED(scaler->Initialize(
                            frame.Get(),
                            kSampleWidth,
                            kSampleHeight,
                            WICBitmapInterpolationModeFant)))
                    {
                        ComPtr<IWICFormatConverter> converter;
                        hr = wicFactory->CreateFormatConverter(
                            converter.GetAddressOf());
                        if (SUCCEEDED(hr) && converter &&
                            SUCCEEDED(converter->Initialize(
                                scaler.Get(),
                                GUID_WICPixelFormat32bppBGRA,
                                WICBitmapDitherTypeNone,
                                nullptr,
                                0.0,
                                WICBitmapPaletteTypeCustom)))
                        {
                            constexpr UINT kStride = kSampleWidth * 4U;
                            std::array<std::uint8_t,
                                       kSampleWidth * kSampleHeight * 4U>
                                pixels{};
                            if (SUCCEEDED(converter->CopyPixels(
                                    nullptr,
                                    kStride,
                                    static_cast<UINT>(pixels.size()),
                                    pixels.data())))
                            {
                                const float lum = ComputeBgraLuminance(
                                    pixels.data(),
                                    static_cast<std::size_t>(kSampleWidth) *
                                        kSampleHeight);
                                return {lum, IsLightBackdropLuminance(lum), true};
                            }
                        }
                    }
                }
            }
        }
    }

    const COLORREF col = GetSysColor(COLOR_DESKTOP);
    const float    lum = static_cast<float>(std::clamp(
        (0.2126 * static_cast<double>(GetRValue(col)) +
         0.7152 * static_cast<double>(GetGValue(col)) +
         0.0722 * static_cast<double>(GetBValue(col))) /
            255.0,
        0.0,
        1.0));
    return {lum, IsLightBackdropLuminance(lum), false};
}

}  // namespace yuki::windows
