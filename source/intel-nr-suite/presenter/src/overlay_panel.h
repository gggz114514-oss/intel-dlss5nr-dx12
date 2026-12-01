#pragma once

#include "ipc_protocol.h"
#include "hotkey_config.h"
#include "upscaler_interface.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <windows.h>

namespace ovl
{
struct PanelConfig
{
    bool enableOverlay = true;
    bool enableNr = true;
    bool enableFg = true;
    int fgMultiplier = 2; // 2=2X, 3=3X, 4=4X
    bool enableXeLl = true;
    int baseFpsLimit = 0;
    bool detachedWindow = false;
    bool excludeFromCapture = false;
    bool keepAspect = true;
    bool mouseMapEnabled = true;
    bool scaleCursor = true;
    bool screenshotAB = false;
    int captureDuplicates = 1;
    int opticalFlowMode = 0;
    bool splitCompare = false;
    bool enableStabilizer = false;
    bool enableHud = true;
    bool syncBackpressure = true;
    HotkeyBindings hotkeys = DefaultHotkeys(false);
    bool hotkeyBlockGame = true;

    KeyBinding Hotkey(HotkeyAction action) const { return hotkeys[size_t(action)]; }

    void LoadHotkeys(const wchar_t* path)
    {
        constexpr wchar_t section[] = L"IntelNR_Overlay";
        for (size_t i = 0; i < hotkeys.size(); ++i)
        {
            wchar_t value[64] {};
            const DWORD length = GetPrivateProfileStringW(section, kHotkeyIniKeys[i], L"", value, ARRAYSIZE(value), path);
            if (length && length < ARRAYSIZE(value) - 1)
                ParseHotkey(value, hotkeys[i]);
        }
        hotkeyBlockGame = GetPrivateProfileIntW(section, L"HotkeyBlockGame", 1, path) != 0;
    }

    bool SaveHotkeys(const wchar_t* path) const
    {
        constexpr wchar_t section[] = L"IntelNR_Overlay";
        bool ok = true;
        for (size_t i = 0; i < hotkeys.size(); ++i)
            ok &= WritePrivateProfileStringW(section, kHotkeyIniKeys[i], FormatHotkey(hotkeys[i]).c_str(), path) != FALSE;
        ok &= WritePrivateProfileStringW(section, L"HotkeyBlockGame", hotkeyBlockGame ? L"1" : L"0", path) != FALSE;
        return ok;
    }

    // Stage 2: Decoupled Super Resolution + Fullscreen Monitor Scaling
    bool scaleToMonitor = false;     // Expand overlay window to full monitor resolution
    int upscalerMode = 0;            // 0=Off/Bilinear, 1=Intel VSR, 2=XeSS 2, 3=FSR4 XMX
    int fsrProviderIndex = 0;        // 0=Auto(newest XMX), 1..N=enumerated FFX provider
    int fsrPresetMode = 0;           // 0=Auto, 1=DRS/Preset4
    int fsrColorSpace = 0;           // 0=Auto, 1=sRGB, 2=PQ, 3=Linear
    float upscalerSharpness = 0.0f;  // 0..1 (FSR RCAS)
    float fsrVelocityFactor = 1.0f;  // 0..1
    float fsrReactiveScale = 1.0f;   // 0..2
    float fsrShadingScale = 1.0f;    // 0..2
    int xessQuality = 0;             // 0=Auto, 1..7 (UltraPerf..NativeAA)
    int xessNetworkModel = 0;        // 0=Auto, 1..6 (KPSS, SPLAT, M3..M6)
    int vsrQuality = 0;              // 0=VSR AI(2), 1=VPE Fast(1), 2=VPE Basic(0)

    UpscalerOptions BuildUpscalerOptions() const
    {
        UpscalerOptions o {};
        o.fsrProviderIndex = std::max(0, fsrProviderIndex);
        o.fsrPresetMode = std::clamp(fsrPresetMode, 0, 1);
        o.fsrColorSpace = std::clamp(fsrColorSpace, 0, 3);
        o.fsrSharpness = std::clamp(upscalerSharpness, 0.0f, 1.0f);
        o.fsrVelocityFactor = std::clamp(fsrVelocityFactor, 0.0f, 1.0f);
        o.fsrReactiveScale = std::clamp(fsrReactiveScale, 0.0f, 2.0f);
        o.fsrShadingScale = std::clamp(fsrShadingScale, 0.0f, 2.0f);
        o.xessQuality = std::clamp(xessQuality, 0, 7);
        o.xessNetworkModel = std::clamp(xessNetworkModel, 0, 6);
        o.vsrQuality = std::clamp(vsrQuality, 0, 2);
        return o;
    }

    // Intel NR controls (aligned 1:1 with OptiScaler Insert menu)
    int nrModel = 0;                 // 0=Full, 1=Small
    int nrInputHeight = 0;           // 0=Native, else 240..2160
    int nrStyle = 0;                 // 0=经典, 1=自然, 2=电影
    float nrIntensity = 1.0f;        // 0..2
    float nrStructure = 1.0f;        // 0..2
    float nrTone = 1.0f;             // 0..2
    bool nrAutoMask = true;          // 自动遮罩
    bool nrSkinEnabled = false;      // 独立肤质强度
    float nrSkin = 0.0f;             // 0..2
    float nrDisplayStrength = 1.0f;  // 0..1
    bool nrExtrapolationEnabled = false;
    float nrExtrapolation = 1.0f;    // 1..4
    int nrSourceEncoding = 0;        // 0=Auto,1=sRGB,2=Linear,3=PQ709,4=Gamma22,5=PQ2020
    int nrInputCodec = 0;            // 0=Auto,1=Divisor,2=Display
    float nrLinearUnitNits = 0.0f;   // 0..1000
    float nrShadowFloor = 0.35f;     // 0..1 (暗部效果强度)

    float stabAlpha = 0.70f;
    float stabThreshold = 0.15f;

    bool depthInverted = true;
    bool flipMvX = false;
    bool flipMvY = false;
    float mvScaleX = 1.0f;
    float mvScaleY = 1.0f;

    bool resetHistoryReq = false;

    void ResetDefaultsFrom(const IntelNrOverlayIpc* ref = nullptr)
    {
        enableOverlay = true;
        enableNr = true;
        enableFg = ref ? ((ref->flags & OVL_FLAG_ENABLE_FG) != 0) : true;
        fgMultiplier = ref ? std::clamp(static_cast<int>(ref->fgInterpCount) + 1, 2, 4) : 2;
        enableXeLl = true;
        baseFpsLimit = 0;
        detachedWindow = false;
        excludeFromCapture = false;
        keepAspect = mouseMapEnabled = scaleCursor = true;
        screenshotAB = false;
        captureDuplicates = 1;
        opticalFlowMode = 0;
        splitCompare = false;
        enableStabilizer = false;
        enableHud = true;
        syncBackpressure = ref ? ((ref->flags & OVL_FLAG_SYNC_BACKPRESSURE) != 0) : true;
        scaleToMonitor = false;
        upscalerMode = 0;
        fsrProviderIndex = 0;
        fsrPresetMode = 0;
        fsrColorSpace = 0;
        upscalerSharpness = 0.0f;
        fsrVelocityFactor = 1.0f;
        fsrReactiveScale = 1.0f;
        fsrShadingScale = 1.0f;
        xessQuality = 0;
        xessNetworkModel = 0;
        vsrQuality = 0;

        nrModel = ref ? (ref->nrModel ? 1 : 0) : 0;
        nrInputHeight = ref ? static_cast<int>(ref->nrInputHeight) : 0;
        nrStyle = ref ? std::clamp(static_cast<int>(ref->nrStyle), 0, 2) : 0;
        nrIntensity = 1.0f;
        nrStructure = 1.0f;
        nrTone = 1.0f;
        nrAutoMask = true;
        nrSkinEnabled = false;
        nrSkin = 0.0f;
        nrDisplayStrength = 1.0f;
        nrExtrapolationEnabled = false;
        nrExtrapolation = 1.0f;
        nrSourceEncoding = 0;
        nrInputCodec = 0;
        nrLinearUnitNits = 0.0f;
        nrShadowFloor = 0.35f;

        stabAlpha = 0.70f;
        stabThreshold = 0.15f;
        depthInverted = ref ? ((ref->flags & OVL_FLAG_DEPTH_INVERTED) != 0) : true;
        flipMvX = ref ? ((ref->flags & OVL_FLAG_FLIP_MV_X) != 0) : false;
        flipMvY = ref ? ((ref->flags & OVL_FLAG_FLIP_MV_Y) != 0) : false;
        const bool reNative = ref && (ref->flags & OVL_FLAG_RE_NATIVE);
        mvScaleX = (!reNative && ref && std::isfinite(ref->mvScaleX) && ref->mvScaleX != 0.0f) ? ref->mvScaleX : 1.0f;
        mvScaleY = (!reNative && ref && std::isfinite(ref->mvScaleY) && ref->mvScaleY != 0.0f) ? ref->mvScaleY : 1.0f;
    }

    static bool ReadIniBool(const wchar_t* sec, const wchar_t* key, bool defVal, const wchar_t* path)
    {
        return GetPrivateProfileIntW(sec, key, defVal ? 1 : 0, path) != 0;
    }
    static int ReadIniInt(const wchar_t* sec, const wchar_t* key, int defVal, const wchar_t* path)
    {
        return static_cast<int>(GetPrivateProfileIntW(sec, key, defVal, path));
    }
    static float ReadIniFloat(const wchar_t* sec, const wchar_t* key, float defVal, const wchar_t* path)
    {
        wchar_t buf[64] {};
        GetPrivateProfileStringW(sec, key, L"", buf, 64, path);
        if (!buf[0])
            return defVal;
        wchar_t* end = nullptr;
        const float v = std::wcstof(buf, &end);
        return (end != buf && std::isfinite(v)) ? v : defVal;
    }

    static void WriteIniInt(const wchar_t* sec, const wchar_t* key, int val, const wchar_t* path)
    {
        wchar_t buf[32] {};
        std::swprintf(buf, 32, L"%d", val);
        WritePrivateProfileStringW(sec, key, buf, path);
    }
    static void WriteIniFloat(const wchar_t* sec, const wchar_t* key, float val, const wchar_t* path)
    {
        wchar_t buf[32] {};
        std::swprintf(buf, 32, L"%.3f", val);
        WritePrivateProfileStringW(sec, key, buf, path);
    }

    bool LoadIni(const std::filesystem::path& path)
    {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec))
            return false;
        const wchar_t* s = L"IntelNR_Overlay";
        const wchar_t* p = path.c_str();
        LoadHotkeys(p);
        enableOverlay = ReadIniBool(s, L"EnableOverlay", enableOverlay, p);
        enableNr = ReadIniBool(s, L"EnableNR", enableNr, p);
        enableFg = ReadIniBool(s, L"EnableFG", enableFg, p);
        fgMultiplier = std::clamp(ReadIniInt(s, L"FgMultiplier", fgMultiplier, p), 2, 4);
        enableXeLl = ReadIniBool(s, L"EnableXeLL", enableXeLl, p);
        constexpr int oldPacing[] = {0, 1, 2, 4, 6, 9};
        const int old = std::clamp(ReadIniInt(s, L"CapturePacing", 0, p), 0, 5);
        baseFpsLimit = std::clamp(ReadIniInt(s, L"BaseFpsLimit", oldPacing[old], p), 0, 13);
        detachedWindow = ReadIniBool(s, L"DetachedWindow", detachedWindow, p);
        excludeFromCapture = ReadIniBool(s, L"ExcludeFromCapture", excludeFromCapture, p);
        keepAspect = ReadIniBool(s, L"KeepAspect", keepAspect, p);
        mouseMapEnabled = ReadIniBool(s, L"MouseMapEnabled", mouseMapEnabled, p);
        scaleCursor = ReadIniBool(s, L"ScaleCursor", scaleCursor, p);
        screenshotAB = ReadIniBool(s, L"ScreenshotAB", screenshotAB, p);
        captureDuplicates = std::clamp(ReadIniInt(s, L"CaptureDuplicates", captureDuplicates, p), 0, 2);
        opticalFlowMode = std::clamp(ReadIniInt(s, L"OpticalFlowMode", opticalFlowMode, p), 0, 3);
        splitCompare = ReadIniBool(s, L"SplitCompare", splitCompare, p);
        enableStabilizer = ReadIniBool(s, L"EnableStabilizer", enableStabilizer, p);
        enableHud = ReadIniBool(s, L"EnableHud", enableHud, p);
        syncBackpressure = ReadIniBool(s, L"SyncBackpressure", syncBackpressure, p);
        scaleToMonitor = ReadIniBool(s, L"ScaleToMonitor", scaleToMonitor, p);
        upscalerMode = std::clamp(ReadIniInt(s, L"UpscalerMode", upscalerMode, p), 0, 3);
        fsrProviderIndex = std::max(0, ReadIniInt(s, L"FsrProviderIndex", fsrProviderIndex, p));
        fsrPresetMode = std::clamp(ReadIniInt(s, L"FsrPresetMode", fsrPresetMode, p), 0, 1);
        fsrColorSpace = std::clamp(ReadIniInt(s, L"FsrColorSpace", fsrColorSpace, p), 0, 3);
        upscalerSharpness = std::clamp(ReadIniFloat(s, L"UpscalerSharpness", upscalerSharpness, p), 0.0f, 1.0f);
        fsrVelocityFactor = std::clamp(ReadIniFloat(s, L"FsrVelocityFactor", fsrVelocityFactor, p), 0.0f, 1.0f);
        fsrReactiveScale = std::clamp(ReadIniFloat(s, L"FsrReactiveScale", fsrReactiveScale, p), 0.0f, 2.0f);
        fsrShadingScale = std::clamp(ReadIniFloat(s, L"FsrShadingScale", fsrShadingScale, p), 0.0f, 2.0f);
        xessQuality = std::clamp(ReadIniInt(s, L"XeSSQuality", xessQuality, p), 0, 7);
        xessNetworkModel = std::clamp(ReadIniInt(s, L"XeSSNetworkModel", xessNetworkModel, p), 0, 6);
        vsrQuality = std::clamp(ReadIniInt(s, L"VsrQuality", vsrQuality, p), 0, 2);
        nrModel = ReadIniInt(s, L"NrModel", nrModel, p) ? 1 : 0;
        nrInputHeight = std::max(0, ReadIniInt(s, L"NrInputHeight", nrInputHeight, p));
        nrStyle = std::clamp(ReadIniInt(s, L"NrStyle", nrStyle, p), 0, 2);
        nrIntensity = std::clamp(ReadIniFloat(s, L"NrIntensity", nrIntensity, p), 0.0f, 2.0f);
        nrStructure = std::clamp(ReadIniFloat(s, L"NrStructure", nrStructure, p), 0.0f, 2.0f);
        nrTone = std::clamp(ReadIniFloat(s, L"NrTone", nrTone, p), 0.0f, 2.0f);
        nrAutoMask = ReadIniBool(s, L"NrAutoMask", nrAutoMask, p);
        nrSkinEnabled = ReadIniBool(s, L"NrSkinEnabled", nrSkinEnabled, p);
        nrSkin = std::clamp(ReadIniFloat(s, L"NrSkin", nrSkin, p), 0.0f, 2.0f);
        nrDisplayStrength = std::clamp(ReadIniFloat(s, L"NrDisplayStrength", nrDisplayStrength, p), 0.0f, 1.0f);
        nrExtrapolationEnabled = ReadIniBool(s, L"NrExtrapolationEnabled", nrExtrapolationEnabled, p);
        nrExtrapolation = std::clamp(ReadIniFloat(s, L"NrExtrapolation", nrExtrapolation, p), 1.0f, 4.0f);
        nrSourceEncoding = std::clamp(ReadIniInt(s, L"NrSourceEncoding", nrSourceEncoding, p), 0, 5);
        nrInputCodec = std::clamp(ReadIniInt(s, L"NrInputCodec", nrInputCodec, p), 0, 2);
        nrLinearUnitNits = std::clamp(ReadIniFloat(s, L"NrLinearUnitNits", nrLinearUnitNits, p), 0.0f, 1000.0f);
        nrShadowFloor = std::clamp(ReadIniFloat(s, L"NrShadowFloor", nrShadowFloor, p), 0.0f, 1.0f);
        stabAlpha = std::clamp(ReadIniFloat(s, L"StabAlpha", stabAlpha, p), 0.0f, 0.95f);
        stabThreshold = std::clamp(ReadIniFloat(s, L"StabThreshold", stabThreshold, p), 0.02f, 1.0f);
        depthInverted = ReadIniBool(s, L"DepthInverted", depthInverted, p);
        flipMvX = ReadIniBool(s, L"FlipMvX", flipMvX, p);
        flipMvY = ReadIniBool(s, L"FlipMvY", flipMvY, p);
        mvScaleX = ReadIniFloat(s, L"MvScaleX", mvScaleX, p);
        mvScaleY = ReadIniFloat(s, L"MvScaleY", mvScaleY, p);
        if (mvScaleX == 0.0f || !std::isfinite(mvScaleX)) mvScaleX = 1.0f;
        if (mvScaleY == 0.0f || !std::isfinite(mvScaleY)) mvScaleY = 1.0f;
        return true;
    }

    void SaveIni(const std::filesystem::path& path) const
    {
        const wchar_t* s = L"IntelNR_Overlay";
        const wchar_t* p = path.c_str();
        WriteIniInt(s, L"EnableOverlay", enableOverlay ? 1 : 0, p);
        WriteIniInt(s, L"EnableNR", enableNr ? 1 : 0, p);
        WriteIniInt(s, L"EnableFG", enableFg ? 1 : 0, p);
        WriteIniInt(s, L"FgMultiplier", std::clamp(fgMultiplier, 2, 4), p);
        WriteIniInt(s, L"EnableXeLL", enableXeLl ? 1 : 0, p);
        WriteIniInt(s, L"BaseFpsLimit", baseFpsLimit, p);
        WriteIniInt(s, L"DetachedWindow", detachedWindow, p);
        WriteIniInt(s, L"ExcludeFromCapture", excludeFromCapture ? 1 : 0, p);
        WriteIniInt(s, L"KeepAspect", keepAspect, p);
        WriteIniInt(s, L"MouseMapEnabled", mouseMapEnabled, p);
        WriteIniInt(s, L"ScaleCursor", scaleCursor, p);
        WriteIniInt(s, L"ScreenshotAB", screenshotAB, p);
        WriteIniInt(s, L"CaptureDuplicates", captureDuplicates, p);
        WriteIniInt(s, L"OpticalFlowMode", opticalFlowMode, p);
        WriteIniInt(s, L"SplitCompare", splitCompare ? 1 : 0, p);
        WriteIniInt(s, L"EnableStabilizer", enableStabilizer ? 1 : 0, p);
        WriteIniInt(s, L"EnableHud", enableHud ? 1 : 0, p);
        WriteIniInt(s, L"SyncBackpressure", syncBackpressure ? 1 : 0, p);
        WriteIniInt(s, L"ScaleToMonitor", scaleToMonitor ? 1 : 0, p);
        WriteIniInt(s, L"UpscalerMode", std::clamp(upscalerMode, 0, 3), p);
        WriteIniInt(s, L"FsrProviderIndex", std::max(0, fsrProviderIndex), p);
        WriteIniInt(s, L"FsrPresetMode", std::clamp(fsrPresetMode, 0, 1), p);
        WriteIniInt(s, L"FsrColorSpace", std::clamp(fsrColorSpace, 0, 3), p);
        WriteIniFloat(s, L"UpscalerSharpness", upscalerSharpness, p);
        WriteIniFloat(s, L"FsrVelocityFactor", fsrVelocityFactor, p);
        WriteIniFloat(s, L"FsrReactiveScale", fsrReactiveScale, p);
        WriteIniFloat(s, L"FsrShadingScale", fsrShadingScale, p);
        WriteIniInt(s, L"XeSSQuality", std::clamp(xessQuality, 0, 7), p);
        WriteIniInt(s, L"XeSSNetworkModel", std::clamp(xessNetworkModel, 0, 6), p);
        WriteIniInt(s, L"VsrQuality", std::clamp(vsrQuality, 0, 2), p);
        WriteIniInt(s, L"NrModel", nrModel ? 1 : 0, p);
        WriteIniInt(s, L"NrInputHeight", nrInputHeight, p);
        WriteIniInt(s, L"NrStyle", std::clamp(nrStyle, 0, 2), p);
        WriteIniFloat(s, L"NrIntensity", nrIntensity, p);
        WriteIniFloat(s, L"NrStructure", nrStructure, p);
        WriteIniFloat(s, L"NrTone", nrTone, p);
        WriteIniInt(s, L"NrAutoMask", nrAutoMask ? 1 : 0, p);
        WriteIniInt(s, L"NrSkinEnabled", nrSkinEnabled ? 1 : 0, p);
        WriteIniFloat(s, L"NrSkin", nrSkin, p);
        WriteIniFloat(s, L"NrDisplayStrength", nrDisplayStrength, p);
        WriteIniInt(s, L"NrExtrapolationEnabled", nrExtrapolationEnabled ? 1 : 0, p);
        WriteIniFloat(s, L"NrExtrapolation", nrExtrapolation, p);
        WriteIniInt(s, L"NrSourceEncoding", nrSourceEncoding, p);
        WriteIniInt(s, L"NrInputCodec", nrInputCodec, p);
        WriteIniFloat(s, L"NrLinearUnitNits", nrLinearUnitNits, p);
        WriteIniFloat(s, L"NrShadowFloor", nrShadowFloor, p);
        WriteIniFloat(s, L"StabAlpha", stabAlpha, p);
        WriteIniFloat(s, L"StabThreshold", stabThreshold, p);
        WriteIniInt(s, L"DepthInverted", depthInverted ? 1 : 0, p);
        WriteIniInt(s, L"FlipMvX", flipMvX ? 1 : 0, p);
        WriteIniInt(s, L"FlipMvY", flipMvY ? 1 : 0, p);
        WriteIniFloat(s, L"MvScaleX", mvScaleX, p);
        WriteIniFloat(s, L"MvScaleY", mvScaleY, p);
    }

    void ApplyToSnapshot(IntelNrOverlayIpc& snap, bool menuOpen)
    {
        // Preserve hardware guide/colorspace flags supplied by the active feeder/proxy
        const uint32_t keepMask = OVL_FLAG_HAS_MV | OVL_FLAG_HAS_DEPTH | OVL_FLAG_FLAT_DEPTH | OVL_FLAG_HDR_PQ |
                                  OVL_FLAG_HDR_SCRGB | OVL_FLAG_RESET_HISTORY | OVL_FLAG_HAS_PRE_UI |
                                  OVL_FLAG_HAS_UI_MASK | OVL_FLAG_RE_NATIVE;
        uint32_t fl = snap.flags & keepMask;

        if (enableOverlay || menuOpen)
            fl |= OVL_FLAG_ENABLE_OVERLAY;
        if (enableNr)
            fl |= OVL_FLAG_ENABLE_NR;
        if (enableFg && !menuOpen)
            fl |= OVL_FLAG_ENABLE_FG;
        if (depthInverted)
            fl |= OVL_FLAG_DEPTH_INVERTED;
        if (flipMvX)
            fl |= OVL_FLAG_FLIP_MV_X;
        if (flipMvY)
            fl |= OVL_FLAG_FLIP_MV_Y;
        if (syncBackpressure)
            fl |= OVL_FLAG_SYNC_BACKPRESSURE;
        if (splitCompare)
            fl |= OVL_FLAG_SPLIT_COMPARE;
        if (enableStabilizer)
            fl |= OVL_FLAG_ENABLE_STABILIZER;
        if (enableHud)
            fl |= OVL_FLAG_ENABLE_HUD;
        if (resetHistoryReq)
        {
            fl |= OVL_FLAG_RESET_HISTORY;
            resetHistoryReq = false;
        }

        snap.flags = fl;
        snap.nrModel = nrModel ? 1u : 0u;
        snap.nrInputHeight = static_cast<uint32_t>(std::max(0, nrInputHeight));
        snap.nrStyle = static_cast<uint32_t>(std::clamp(nrStyle, 0, 2));
        snap.nrIntensity = std::clamp(nrIntensity, 0.0f, 2.0f);
        snap.nrTone = std::clamp(nrTone, 0.0f, 2.0f);
        snap.nrDisplayStrength = std::clamp(nrDisplayStrength, 0.0f, 1.0f);
        snap.nrExtrapolation = nrExtrapolationEnabled ? std::clamp(nrExtrapolation, 1.0f, 4.0f) : 1.0f;
        snap.nrShadowFloor = std::clamp(nrShadowFloor, 0.0f, 1.0f);
        snap.stabAlpha = std::clamp(stabAlpha, 0.0f, 0.95f);
        snap.stabThreshold = std::clamp(stabThreshold, 0.02f, 1.0f);
        snap.fgInterpCount = static_cast<uint32_t>(std::clamp(fgMultiplier - 1, 1, 3));

        const bool hadMv = (fl & OVL_FLAG_HAS_MV) != 0;
        const bool reNative = (fl & OVL_FLAG_RE_NATIVE) != 0;
        const float scaleX = reNative ? snap.mvScaleX : mvScaleX;
        const float scaleY = reNative ? snap.mvScaleY : mvScaleY;
        const float rawSx = (std::isfinite(scaleX) && scaleX != 0.0f) ? scaleX : 1.0f;
        const float rawSy = (std::isfinite(scaleY) && scaleY != 0.0f) ? scaleY : 1.0f;
        snap.mvScaleX = (hadMv && flipMvX) ? -rawSx : rawSx;
        snap.mvScaleY = (hadMv && flipMvY) ? -rawSy : rawSy;
    }
};

inline void HelpMarker(const char* desc)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(desc);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

inline void ApplyOptiStyle()
{
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 6.0f;
    st.ChildRounding = 5.0f;
    st.FrameRounding = 4.0f;
    st.GrabRounding = 4.0f;
    st.PopupRounding = 5.0f;
    st.ScrollbarRounding = 5.0f;
    st.WindowBorderSize = 1.0f;
    st.ChildBorderSize = 1.0f;
    st.FrameBorderSize = 0.0f;
    st.WindowPadding = ImVec2(14.0f, 12.0f);
    st.FramePadding = ImVec2(8.0f, 4.0f);
    st.ItemSpacing = ImVec2(8.0f, 6.0f);

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = ImVec4(0.93f, 0.95f, 0.98f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.56f, 0.62f, 0.72f, 1.00f);
    c[ImGuiCol_WindowBg] = ImVec4(0.067f, 0.078f, 0.106f, 0.94f);
    c[ImGuiCol_ChildBg] = ImVec4(0.090f, 0.106f, 0.145f, 0.92f);
    c[ImGuiCol_PopupBg] = ImVec4(0.085f, 0.100f, 0.135f, 0.97f);
    c[ImGuiCol_Border] = ImVec4(0.20f, 0.25f, 0.34f, 0.85f);
    c[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.16f, 0.22f, 0.88f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.23f, 0.32f, 0.95f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.32f, 0.46f, 1.00f);
    c[ImGuiCol_TitleBg] = ImVec4(0.06f, 0.07f, 0.10f, 0.96f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.11f, 0.22f, 0.36f, 0.98f);
    c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.06f, 0.07f, 0.10f, 0.75f);
    c[ImGuiCol_CheckMark] = ImVec4(0.38f, 0.74f, 0.98f, 1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.24f, 0.56f, 0.84f, 0.95f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.38f, 0.74f, 0.98f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.16f, 0.32f, 0.50f, 0.82f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.45f, 0.70f, 0.95f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.28f, 0.56f, 0.86f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.15f, 0.30f, 0.48f, 0.80f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.21f, 0.43f, 0.68f, 0.95f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.27f, 0.54f, 0.84f, 1.00f);
    c[ImGuiCol_Separator] = ImVec4(0.20f, 0.25f, 0.34f, 0.80f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.06f, 0.07f, 0.10f, 0.70f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.20f, 0.36f, 0.56f, 0.75f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.26f, 0.48f, 0.74f, 0.90f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.32f, 0.58f, 0.88f, 1.00f);
}

struct PanelUiResult
{
    bool hotkeysChanged = false;
    bool screenshot = false;
    bool openScreenshots = false;
    bool changed = false;
    bool saveClicked = false;
    bool closeRequested = false;
};

struct PanelTelemetry
{
    bool externalCapture = false;
    bool obsCapture = false;
    const char* screenshotStatus = nullptr;
    bool amdOpticalFlow = false;
    bool sourceOpticalFlow = false;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t outWidth = 0;
    uint32_t outHeight = 0;
    uint32_t rawFlags = 0;
    uint32_t maxFgInterp = 3;
    int32_t lastNrRc = 0;
    int32_t lastFgResult = 0;
    bool nrActive = false;
    bool srActive = false;
    bool fgActive = false;
    bool xellReady = false;
    const char* srName = "Off";
    const char* srStatus = "";
    const std::vector<UpscalerProviderInfo>* srProviders = nullptr;
    float baseFps = 0.0f;
    float outFps = 0.0f;
    float baseMs = 0.0f;
    float outMs = 0.0f;
    float pipeMs = 0.0f;
    float refreshHz = 60.0f;
    uint32_t gameplayFgMult = 1;
    int suggestedGameFps = 0;
    float nrMeanDiff = 0.0f;
    float nrMaxDiff = 0.0f;
};

inline std::string HotkeyText(KeyBinding key)
{
    const auto text = FormatHotkey(key);
    std::string ascii;
    for (const auto c : text)
        ascii.push_back(static_cast<char>(c));
    return ascii;
}

inline std::string HotkeyLabel(const char* label, KeyBinding key, const char* id)
{
    return std::string(label) + " [" + HotkeyText(key) + "]###" + id;
}

inline PanelUiResult DrawUnifiedPanel(PanelConfig& cfg, const PanelTelemetry& tel, ULONGLONG& savedToastUntilTick,
                                     int& recordHotkey)
{
    PanelUiResult res {};
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const bool compact = disp.x <= 720 || disp.y <= 540;
    const float margin = compact ? 6.0f : 16.0f;
    const float maxW = std::max(1.0f, disp.x - 2 * margin);
    const float maxH = std::max(1.0f, disp.y - 2 * margin);
    const float winW = std::min(560.0f, maxW);
    const float winH = std::min(680.0f, maxH);

    ImGui::SetNextWindowSize(ImVec2(winW, winH), ImGuiCond_FirstUseEver);
    static ImVec2 previousDisplay {};
    if (disp.x < previousDisplay.x || disp.y < previousDisplay.y)
        ImGui::SetNextWindowSize(ImVec2(winW, winH), ImGuiCond_Always);
    previousDisplay = disp;
    ImGui::SetNextWindowPos(ImVec2(std::max(margin, (disp.x - winW) * 0.5f), std::max(margin, (disp.y - winH) * 0.5f)),
                            ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(compact ? 300.0f : 360.0f, maxW),
                                               std::min(compact ? 240.0f : 300.0f, maxH)), ImVec2(maxW, maxH));

    if (compact)
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 5));
    bool openFlag = true;
    const auto title = HotkeyLabel("Intel NR + 原生 XeFG 控制面板", cfg.Hotkey(HotkeyAction::TogglePanel), "IntelNRNativePanel");
    const bool visible = ImGui::Begin(title.c_str(), &openFlag,
                                      ImGuiWindowFlags_NoCollapse);
    if (compact)
        ImGui::PopStyleVar();
    const ImVec2 size = ImGui::GetWindowSize();
    const ImVec2 position = ImGui::GetWindowPos();
    const ImVec2 clamped(std::clamp(position.x, margin, std::max(margin, disp.x - size.x - margin)),
                         std::clamp(position.y, margin, std::max(margin, disp.y - size.y - margin)));
    if (clamped.x != position.x || clamped.y != position.y)
        ImGui::SetWindowPos(clamped);
    if (!visible)
    {
        ImGui::End();
        res.closeRequested = !openFlag;
        return res;
    }

    const bool reNative = (tel.rawFlags & OVL_FLAG_RE_NATIVE) != 0;
    // Telemetry header card (matches OptiScaler top info banner)
    if (ImGui::BeginChild("##TelCard", ImVec2(0.0f, compact ? 106.0f : 114.0f), ImGuiChildFlags_Borders))
    {
        const char* csLabel = (tel.rawFlags & OVL_FLAG_HDR_PQ)
                                  ? "HDR10 PQ"
                                  : ((tel.rawFlags & OVL_FLAG_HDR_SCRGB) ? "scRGB HDR" : "SDR");
        const char* guideLabel = reNative ? "原生 MV + 深度" : tel.amdOpticalFlow ? "AMD 光流" :
                                 tel.sourceOpticalFlow ? "ReShade 光流" : "零 MV";
        const char* routeLabel = reNative ? "REFramework" : "原生直通 (无 OptiScaler)";
        const uint32_t dispW = tel.outWidth ? tel.outWidth : tel.width;
        const uint32_t dispH = tel.outHeight ? tel.outHeight : tel.height;
        if (dispW != tel.width || dispH != tel.height)
            ImGui::Text("%s  |  %ux%u -> %ux%u  |  %s  |  %s",
                        routeLabel, tel.width, tel.height, dispW, dispH, csLabel, guideLabel);
        else
            ImGui::Text("%s  |  %ux%u  |  %s  |  %s",
                        routeLabel, tel.width, tel.height, csLabel, guideLabel);
        ImGui::TextColored(ImVec4(0.45f, 0.96f, 0.70f, 1.0f),
                           "输出: %.1f FPS (%.2f ms)   |   原始: %.1f FPS (%.2f ms)",
                           tel.outFps, tel.outMs, tel.baseFps, tel.baseMs);
        ImGui::TextDisabled("NR: %s | 超分: %s | 原生 XeFG: %s | XeLL: %s",
                            tel.nrActive ? "运行中" : (cfg.enableNr ? "等待" : "关闭"),
                            tel.srActive ? tel.srName : (cfg.upscalerMode ? "回退" : "关闭"),
                            cfg.enableFg ? "就绪(菜单暂停)" : "关闭",
                            (tel.xellReady && cfg.enableXeLl) ? "开" : "关");
        if (tel.pipeMs <= 0)
            ImGui::TextDisabled("增强管线采样中…");
        else
        {
            if (tel.suggestedGameFps)
                ImGui::Text("增强管线: %.1f ms | 建议游戏锁帧: ≤ %d fps", tel.pipeMs, tel.suggestedGameFps);
            else
                ImGui::Text("增强管线: %.1f ms | 建议游戏锁帧: < 24 fps", tel.pipeMs);
            ImGui::TextDisabled("刷新率 %.0f Hz ÷ %uX，保守留余量", tel.refreshHz, tel.gameplayFgMult);
        }
    }
    ImGui::EndChild();

    static int lastCustomHeight = 720;
    static int draftHeight = 720;
    static bool draggingHeight = false;
    if (cfg.nrInputHeight > 0)
        lastCustomHeight = cfg.nrInputHeight;

    const float footerH = 42.0f;
    if (ImGui::BeginChild("##ScrollBody", ImVec2(0.0f, -footerH), ImGuiChildFlags_None))
    {
        // =========================================================================
        // Section 1: Neural Rendering (Intel NR) — exact OptiScaler Insert layout
        // =========================================================================
        ImGui::SeparatorText("神经渲染 Neural Rendering (Intel NR)");
        res.changed |= ImGui::Checkbox(HotkeyLabel("启用 Intel NR", cfg.Hotkey(HotkeyAction::ToggleNr), "nr").c_str(), &cfg.enableNr);
        ImGui::SameLine();
        res.changed |= ImGui::Checkbox(HotkeyLabel("启用叠加层", cfg.Hotkey(HotkeyAction::ToggleOverlay), "overlay").c_str(), &cfg.enableOverlay);
        ImGui::SameLine();
        res.changed |= ImGui::Checkbox(HotkeyLabel("分屏对比", cfg.Hotkey(HotkeyAction::ToggleSplit), "split").c_str(), &cfg.splitCompare);

        ImGui::BeginDisabled(!cfg.enableNr);
        const char* models[] = { "完整 Full", "精简 Small" };
        res.changed |= ImGui::Combo("网络模型##intelmodel", &cfg.nrModel, models, 2);

        bool nativeRes = (cfg.nrInputHeight == 0);
        if (ImGui::Checkbox("原生输入分辨率##intelnative", &nativeRes))
        {
            if (nativeRes)
            {
                cfg.nrInputHeight = 0;
                draggingHeight = false;
            }
            else
            {
                draftHeight = std::clamp(lastCustomHeight, 240, 2160);
                cfg.nrInputHeight = draftHeight;
            }
            res.changed = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("720p"))
        {
            cfg.nrInputHeight = 720;
            lastCustomHeight = draftHeight = 720;
            draggingHeight = false;
            res.changed = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("1080p"))
        {
            cfg.nrInputHeight = 1080;
            lastCustomHeight = draftHeight = 1080;
            draggingHeight = false;
            res.changed = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("原生"))
        {
            cfg.nrInputHeight = 0;
            draggingHeight = false;
            res.changed = true;
        }
        HelpMarker("勾选原生则按游戏渲染分辨率直接跑 NR；取消勾选后可拖动滑块或点 720p/1080p 快捷档位（松手后生效），高于游戏高度时自动按原生输入运行。");

        if (!nativeRes)
        {
            if (!draggingHeight)
                draftHeight = std::clamp(cfg.nrInputHeight ? cfg.nrInputHeight : lastCustomHeight, 240, 2160);
            ImGui::SliderInt("NR 处理高度 (px)##intelheight", &draftHeight, 240, 2160, "%d p");
            if (ImGui::IsItemActive())
                draggingHeight = true;
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                draggingHeight = false;
                draftHeight = std::clamp(draftHeight, 240, 2160);
                lastCustomHeight = draftHeight;
                cfg.nrInputHeight = draftHeight;
                res.changed = true;
            }
        }

        const char* styles[] = { "经典", "自然", "电影" };
        res.changed |= ImGui::Combo("风格##intelstyle", &cfg.nrStyle, styles, 3);

        res.changed |= ImGui::SliderFloat("模型强度##intelintensity", &cfg.nrIntensity, 0.0f, 2.0f, "%.2f");
        HelpMarker("模型输出强度。0-1 混合残差，超过 1 增强亮度变化。");

        res.changed |= ImGui::SliderFloat("结构强度##intelstructure", &cfg.nrStructure, 0.0f, 2.0f, "%.2f");
        HelpMarker("控制模型的结构处理程度。1 为默认；过高可能增强纹理和边缘。");

        res.changed |= ImGui::SliderFloat("局部色调##inteltone", &cfg.nrTone, 0.0f, 2.0f, "%.2f");
        HelpMarker("网络色调强度。0 关闭该项增强，1 为标准强度。");

        res.changed |= ImGui::Checkbox("自动遮罩##intelautomask", &cfg.nrAutoMask);
        ImGui::BeginDisabled(!cfg.nrAutoMask);
        ImGui::SameLine();
        res.changed |= ImGui::Checkbox("独立肤质强度##intelskinon", &cfg.nrSkinEnabled);
        HelpMarker("关闭时肤质强度跟随结构强度。");
        if (cfg.nrSkinEnabled)
            res.changed |= ImGui::SliderFloat("肤质结构##intelskin", &cfg.nrSkin, 0.0f, 2.0f, "%.2f");
        ImGui::EndDisabled();

        res.changed |= ImGui::SliderFloat("最终混合强度##inteldisplay", &cfg.nrDisplayStrength, 0.0f, 1.0f, "%.2f");

        res.changed |= ImGui::Checkbox("启用残差外推##intelextrapolationon", &cfg.nrExtrapolationEnabled);
        if (cfg.nrExtrapolationEnabled)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(160.0f);
            res.changed |= ImGui::SliderFloat("外推倍率##intelextrapolation", &cfg.nrExtrapolation, 1.0f, 4.0f, "%.2f");
            HelpMarker("1 保持原效果，2 将 NR 残差放大到两倍。");
        }
        ImGui::EndDisabled();

        // =========================================================================
        // Section 2: Super Resolution (Decoupled Stage 2: NR -> SR -> XeFG)
        // =========================================================================
        ImGui::Spacing();
        ImGui::SeparatorText("超分 Super Resolution (NR -> 超分 -> 补帧)");

        res.changed |= ImGui::Checkbox("缩放铺满显示器 (Scale to Monitor)##scalemon", &cfg.scaleToMonitor);
        HelpMarker("游戏设为 720p/1080p 窗口化或无边框时，开启可将覆盖画面拉满当前显示器原生分辨率做真超分；关闭则 1:1 跟随游戏窗口（零额外开销）。");

        const char* srItems[] = {
            "关闭 / 双线性 (零额外开销)",
            "Intel VSR (硬件视频超分，零第三方DLL)",
            "Intel XeSS 2 (libxess.dll，吃MV+深度)",
            "FSR4 Intel XMX (amd_fidelityfx_upscaler_dx12.dll)"
        };
        res.changed |= ImGui::Combo("超分后端##srmode", &cfg.upscalerMode, srItems, 4);
        HelpMarker("Intel VSR 不使用 MV，仅在输出大于输入时生效。\nXeSS 2 / FSR4 XMX 使用当前来源的 MV 和深度。缺失 DLL 时使用双线性缩放。");

        if (cfg.upscalerMode == 1)
        {
            const char* vsrItems[] = {
                "Intel VSR AI 超分 (HQ, scaling=2，默认)",
                "Intel VPE 快速缩放 (Fast, scaling=1)",
                "Intel VPE 基础缩放 (Basic, scaling=0)"
            };
            res.changed |= ImGui::Combo("VSR 内部档位##vsrq", &cfg.vsrQuality, vsrItems, 3);
        }
        else if (cfg.upscalerMode == 2)
        {
            const char* xessQItems[] = {
                "自动 (按输入/输出比例匹配)",
                "Ultra Performance (3.0x / 100)",
                "Performance (2.0x / 101)",
                "Balanced (1.7x / 102)",
                "Quality (1.5x / 103)",
                "Ultra Quality (1.3x / 104)",
                "Ultra Quality+ (1.2x / 105)",
                "Native AA (1.0x / 106)"
            };
            res.changed |= ImGui::Combo("XeSS 内部超分档位##xessq", &cfg.xessQuality, xessQItems, 8);
            const char* xessMItems[] = {
                "自动 (DLL 默认模型)",
                "KPSS (Model 0)",
                "SPLAT (Model 1)",
                "Model 3 (2)",
                "Model 4 (3)",
                "Model 5 (4)",
                "Model 6 (5)"
            };
            res.changed |= ImGui::Combo("XeSS 网络模型##xessm", &cfg.xessNetworkModel, xessMItems, 7);
        }
        else if (cfg.upscalerMode == 3)
        {
            // Dynamic provider/version dropdown from ffxQuery(FFX_API_QUERY_DESC_TYPE_GET_VERSIONS)
            const auto* provs = tel.srProviders;
            const int provCount = provs ? static_cast<int>(provs->size()) : 0;
            if (provCount > 0 && cfg.fsrProviderIndex > provCount)
                cfg.fsrProviderIndex = 0;
            const char* preview = (cfg.fsrProviderIndex > 0 && cfg.fsrProviderIndex <= provCount)
                                      ? (*provs)[cfg.fsrProviderIndex - 1].name.c_str()
                                      : "自动 (首选最新 4.1.x / 最高 XMX)";
            if (ImGui::BeginCombo("FSR/DLSS 内部版本/变体##fsrprov", preview))
            {
                const bool autoSel = (cfg.fsrProviderIndex == 0);
                if (ImGui::Selectable("自动 (首选最新 4.1.x / 最高 XMX)", autoSel))
                {
                    cfg.fsrProviderIndex = 0;
                    res.changed = true;
                }
                if (autoSel)
                    ImGui::SetItemDefaultFocus();
                for (int i = 0; i < provCount; ++i)
                {
                    const bool sel = (cfg.fsrProviderIndex == i + 1);
                    char itemLbl[128] {};
                    std::snprintf(itemLbl, sizeof(itemLbl), "%s##fsrp_%d", (*provs)[i].name.c_str(), i);
                    if (ImGui::Selectable(itemLbl, sel))
                    {
                        cfg.fsrProviderIndex = i + 1;
                        res.changed = true;
                    }
                    if (sel)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            HelpMarker("直接从 amd_fidelityfx_upscaler_dx12.dll + fsr-original.dll (+ nvngx_dlss.dll) 动态枚举全部内部 Provider（含 4.1.2X / 4.0.2X / Hybrid / Skip / QSkip / ASkip / Lite / DLSS-MX/LX/KX/EX/FX / 3.1.x 等），支持热切换。");

            const char* fsrPresetItems[] = { "自动 (按缩放比自动匹配 Preset 0-5)", "强制动态分辨率模式 (DRS / Preset 4)" };
            res.changed |= ImGui::Combo("FSR 内部预设模式##fsrpre", &cfg.fsrPresetMode, fsrPresetItems, 2);

            const char* fsrCsItems[] = { "自动 (跟随画面)", "Non-Linear sRGB", "Non-Linear PQ", "Linear HDR" };
            res.changed |= ImGui::Combo("FSR 色彩空间##fsrcs", &cfg.fsrColorSpace, fsrCsItems, 4);

            res.changed |= ImGui::SliderFloat("FSR 锐度 (RCAS)##fsrsharp", &cfg.upscalerSharpness, 0.0f, 1.0f, "%.2f");
            if (ImGui::TreeNode("FSR 高级时域参数##fsradv"))
            {
                res.changed |= ImGui::SliderFloat("Velocity Factor##fsrvel", &cfg.fsrVelocityFactor, 0.0f, 1.0f, "%.2f");
                res.changed |= ImGui::SliderFloat("Reactive Scale##fsrreact", &cfg.fsrReactiveScale, 0.0f, 2.0f, "%.2f");
                res.changed |= ImGui::SliderFloat("Shading Scale##fsrshade", &cfg.fsrShadingScale, 0.0f, 2.0f, "%.2f");
                ImGui::TreePop();
            }
        }
        if (tel.srStatus && tel.srStatus[0])
        {
            ImGui::TextColored(tel.srActive ? ImVec4(0.40f, 0.90f, 0.55f, 1.0f) : ImVec4(0.75f, 0.78f, 0.85f, 1.0f),
                               "超分状态: %s", tel.srStatus);
        }

        // =========================================================================
        // Section 3: Frame Generation (Native XeFG + XeLL) — exact OptiScaler logic
        // =========================================================================
        ImGui::Spacing();
        ImGui::SeparatorText("帧生成 Frame Generation (原生 XeFG + XeLL)");

        const int maxMult = std::clamp(static_cast<int>(tel.maxFgInterp) + 1, 2, 4);
        int fgChoice = cfg.enableFg ? std::clamp(cfg.fgMultiplier - 1, 1, maxMult - 1) : 0;
        const char* fgItems[] = { "关闭 (OFF)", "2X (XeFG 原生)", "3X (XeFG 原生)", "4X (XeFG 原生)" };
        if (ImGui::Combo("帧生成倍率 (XeFG)##xefgmult", &fgChoice, fgItems, maxMult))
        {
            if (fgChoice == 0)
            {
                cfg.enableFg = false;
            }
            else
            {
                cfg.enableFg = true;
                cfg.fgMultiplier = fgChoice + 1;
            }
            res.changed = true;
        }
        HelpMarker("直接调用 Intel 原生 libxess_fg.dll + libxell.dll（完整 6 阶段同步标记），不经过 OptiScaler 代理层。");

        res.changed |= ImGui::Checkbox("XeLL 低延迟模式##xell", &cfg.enableXeLl);
        const char* rates[] = {"关闭 (不限)", "自动 (刷新率 ÷ 倍率)", "30", "36", "40", "45", "48", "50",
                               "54", "60", "72", "80", "90", "120"};
        res.changed |= ImGui::Combo("主动基础帧率限制##basefps", &cfg.baseFpsLimit, rates, IM_ARRAYSIZE(rates));
        if (reNative)
            ImGui::TextDisabled("MV 来源：REFramework 原生渲染数据");
        else
        {
            const char* flowModes[] = {"自动", "强制 AMD 光流", "仅 ReShade 光流", "关闭光流 (零 MV)"};
            res.changed |= ImGui::Combo("光流 / MV 来源##opticalflow", &cfg.opticalFlowMode, flowModes, IM_ARRAYSIZE(flowModes));
            if (cfg.opticalFlowMode == 3)
                ImGui::TextDisabled("NR 使用静态历史 (NRB_HISTORY_ZERO_MOTION)");
        }
        if (tel.externalCapture)
        {
            if (!tel.obsCapture)
            {
                const char* duplicateModes[] = {"从不", "动态", "总是"};
                res.changed |= ImGui::Combo("WGC 重复帧过滤##duplicates", &cfg.captureDuplicates,
                                            duplicateModes, IM_ARRAYSIZE(duplicateModes));
            }
        }
        res.changed |= ImGui::Checkbox("独立增强窗口 (不粘原窗)", &cfg.detachedWindow);
        res.changed |= ImGui::Checkbox("防录屏/防抓屏套娃 (ExcludeFromCapture)", &cfg.excludeFromCapture);
        HelpMarker("默认关闭，允许 OBS/驱动录屏/Game Bar 与系统截图正常捕获本 DX12 窗口；仅在极少数外部抓屏出现套娃回环时开启。");
        res.changed |= ImGui::Checkbox("保持画面比例 (防拉伸)", &cfg.keepAspect);
        res.changed |= ImGui::Checkbox("缩放鼠标映射 (零延迟)", &cfg.mouseMapEnabled);
        if (cfg.mouseMapEnabled)
        {
            int cursorSize = cfg.scaleCursor ? 0 : 1;
            const char* sizes[] = {"跟随缩放", "1:1 原大小"};
            if (ImGui::Combo("光标尺寸", &cursorSize, sizes, IM_ARRAYSIZE(sizes)))
            {
                cfg.scaleCursor = cursorSize == 0;
                res.changed = true;
            }
        }
        ImGui::Separator();
        res.screenshot = ImGui::Button(HotkeyLabel("立即拍照", cfg.Hotkey(HotkeyAction::Screenshot), "screenshot").c_str());
        ImGui::SameLine();
        res.openScreenshots = ImGui::SmallButton("打开截图目录");
        res.changed |= ImGui::Checkbox("同时保存同帧原画 (A/B 对比)", &cfg.screenshotAB);
        if (tel.screenshotStatus)
            ImGui::TextUnformatted(tel.screenshotStatus);
        ImGui::SameLine();
        res.changed |= ImGui::Checkbox("左上角 FPS / FG 监控 HUD##hud", &cfg.enableHud);
        ImGui::SameLine();
        res.changed |= ImGui::Checkbox("1:1 同步背压##backpressure", &cfg.syncBackpressure);

        if (ImGui::CollapsingHeader("快捷键设置 (Hotkeys)"))
        {
            constexpr const char* names[] = {"呼出面板", "全屏 / 独立窗切换", "高清拍照", "叠加层开关",
                                              "NR 开关", "分屏对比", "停止捕获"};
            if (ImGui::BeginTable("##hotkeys", 3, ImGuiTableFlags_SizingStretchProp))
            {
                ImGui::TableSetupColumn("##action", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("##record", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("##disable", ImGuiTableColumnFlags_WidthFixed);
                for (size_t i = 0; i < cfg.hotkeys.size(); ++i)
                {
                    if (!HotkeyAvailable(i, tel.externalCapture))
                        continue;
                    ImGui::PushID(int(i));
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextWrapped("%s  [%s]", names[i], HotkeyText(cfg.hotkeys[i]).c_str());
                    for (size_t other = 0; cfg.hotkeys[i].vk && other < cfg.hotkeys.size(); ++other)
                    {
                        if (other != i && HotkeyAvailable(other, tel.externalCapture) && cfg.hotkeys[i] == cfg.hotkeys[other])
                        {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.79f, 0.25f, 1.0f));
                            ImGui::TextWrapped("与「%s」冲突，优先执行列表靠前的动作", names[other]);
                            ImGui::PopStyleColor();
                            break;
                        }
                    }
                    ImGui::TableSetColumnIndex(1);
                    if (ImGui::SmallButton(recordHotkey == int(i) ? "按键… (Esc 取消)###record" : "录制###record"))
                        recordHotkey = recordHotkey == int(i) ? -1 : int(i);
                    ImGui::TableSetColumnIndex(2);
                    if (ImGui::SmallButton("禁用"))
                    {
                        cfg.hotkeys[i] = {};
                        recordHotkey = -1;
                        res.hotkeysChanged = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (recordHotkey >= 0)
                ImGui::TextWrapped("按任意组合键，Esc 取消，Backspace / Delete 禁用。");
            res.hotkeysChanged |= ImGui::Checkbox("拦截已匹配快捷键（防止串键进游戏，推荐）", &cfg.hotkeyBlockGame);
            if (ImGui::Button("恢复默认快捷键"))
            {
                cfg.hotkeys = DefaultHotkeys(tel.externalCapture);
                cfg.hotkeyBlockGame = true;
                recordHotkey = -1;
                res.hotkeysChanged = true;
            }
        }
        else
            recordHotkey = -1;

        // =========================================================================
        // Section 3: Collapsible Advanced Sections (same as OptiScaler)
        // =========================================================================
        ImGui::Spacing();
        if (ImGui::CollapsingHeader("时域防闪烁稳定器 (Temporal Stabilizer)"))
        {
            res.changed |= ImGui::Checkbox("启用稳定器##stab", &cfg.enableStabilizer);
            if (cfg.enableStabilizer)
            {
                res.changed |= ImGui::SliderFloat("历史混合 (History blend)##stabalpha", &cfg.stabAlpha, 0.0f, 0.95f, "%.2f");
                res.changed |= ImGui::SliderFloat("残差阈值 (Residual threshold)##stabth", &cfg.stabThreshold, 0.02f, 1.0f, "%.2f");
            }
        }

        if (ImGui::CollapsingHeader("高级输入适配（独立于艺术风格）"))
        {
            const char* encItems[] = { "Auto", "SDR (sRGB)", "Scene linear", "PQ (BT.709)", "Gamma 2.2", "PQ (BT.2020)" };
            res.changed |= ImGui::Combo("输入颜色编码##intelencoding", &cfg.nrSourceEncoding, encItems, 6);
            const char* codecItems[] = { "Auto", "Divisor", "Display" };
            res.changed |= ImGui::Combo("亮度映射方式##intelcodec", &cfg.nrInputCodec, codecItems, 3);
            res.changed |= ImGui::SliderFloat("线性亮度单位 (0=相对)##intelnits", &cfg.nrLinearUnitNits, 0.0f, 1000.0f, "%.1f");
            res.changed |= ImGui::SliderFloat("暗部效果强度##intelshadowhold", &cfg.nrShadowFloor, 0.0f, 1.0f, "%.2f");
            HelpMarker("0：越暗越保留原图；1：暗部也完整应用 NR。");
        }

        if ((tel.rawFlags & (OVL_FLAG_HAS_MV | OVL_FLAG_HAS_DEPTH)) != 0 &&
            ImGui::CollapsingHeader("引导信号设置 (ReShade MV / Depth)"))
        {
            res.changed |= ImGui::Checkbox("反转深度 (Inverted Depth)", &cfg.depthInverted);
            res.changed |= ImGui::Checkbox("翻转 MV X", &cfg.flipMvX);
            ImGui::SameLine();
            res.changed |= ImGui::Checkbox("翻转 MV Y", &cfg.flipMvY);
            res.changed |= ImGui::InputFloat("MV 缩放 X", &cfg.mvScaleX, 0.1f, 0.5f, "%.2f");
            res.changed |= ImGui::InputFloat("MV 缩放 Y", &cfg.mvScaleY, 0.1f, 0.5f, "%.2f");
            if (ImGui::Button("重置 NR / FG 历史"))
            {
                cfg.resetHistoryReq = true;
                res.changed = true;
            }
        }
    }
    ImGui::EndChild();

    ImGui::Separator();
    if (ImGui::Button("保存设置##intelsave"))
    {
        if (cfg.nrInputHeight > 0 && draggingHeight)
        {
            draftHeight = std::clamp(draftHeight, 240, 2160);
            lastCustomHeight = draftHeight;
            cfg.nrInputHeight = draftHeight;
            draggingHeight = false;
            res.changed = true;
        }
        res.saveClicked = true;
        savedToastUntilTick = GetTickCount64() + 2500;
    }
    ImGui::SameLine();
    if (ImGui::Button("恢复默认##intelreset"))
    {
        cfg.ResetDefaultsFrom(nullptr);
        cfg.hotkeys = DefaultHotkeys(tel.externalCapture);
        cfg.hotkeyBlockGame = true;
        recordHotkey = -1;
        cfg.detachedWindow = tel.externalCapture;
        cfg.resetHistoryReq = true;
        draggingHeight = false;
        lastCustomHeight = draftHeight = 720;
        res.changed = true;
        res.hotkeysChanged = true;
    }
    ImGui::SameLine();
    const auto panelKey = cfg.Hotkey(HotkeyAction::TogglePanel);
    if (ImGui::Button(HotkeyLabel("关闭", panelKey.vk ? panelKey : KeyBinding{VK_ESCAPE}, "close").c_str()))
        res.closeRequested = true;

    if (savedToastUntilTick > 0 && GetTickCount64() < savedToastUntilTick)
    {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.50f, 1.0f), "已保存到 intel_nr_overlay.ini");
    }

    ImGui::End();
    if (!openFlag)
        res.closeRequested = true;
    return res;
}
} // namespace ovl
