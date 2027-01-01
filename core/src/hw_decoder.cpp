#include "hw_decoder.h"
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <unordered_map>

static std::mutex g_hw_fmt_mutex;
static std::unordered_map<const AVCodecContext*, enum AVPixelFormat> g_hw_pix_fmt_map;

enum AVPixelFormat get_hw_format(AVCodecContext* ctx, const enum AVPixelFormat* pix_fmts) {
    enum AVPixelFormat target_fmt = AV_PIX_FMT_NONE;
    {
        std::lock_guard<std::mutex> lock(g_hw_fmt_mutex);
        auto it = g_hw_pix_fmt_map.find(ctx);
        if (it != g_hw_pix_fmt_map.end()) {
            target_fmt = it->second;
        }
    }
    const enum AVPixelFormat* p;
    if (target_fmt != AV_PIX_FMT_NONE) {
        for (p = pix_fmts; *p != -1; p++) {
            if (*p == target_fmt) {
                return *p;
            }
        }
    }
    std::cerr << "[VMP HW] Note: Hardware surface format unavailable. Falling back to software decoding." << std::endl;
    for (p = pix_fmts; *p != -1; p++) {
        const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(*p);
        if (desc && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL)) {
            return *p;
        }
    }
    return pix_fmts[0];
}

HardwareDecoder::HardwareDecoder() {}

HardwareDecoder::~HardwareDecoder() {
    release();
}

void HardwareDecoder::release() {
    if (registered_ctx) {
        std::lock_guard<std::mutex> lock(g_hw_fmt_mutex);
        g_hw_pix_fmt_map.erase(registered_ctx);
        registered_ctx = nullptr;
    }
    if (hw_device_ctx) {
        av_buffer_unref(&hw_device_ctx);
        hw_device_ctx = nullptr;
    }
    active_device_type = AV_HWDEVICE_TYPE_NONE;
    active_pix_fmt = AV_PIX_FMT_NONE;
}

std::vector<std::string> HardwareDecoder::get_supported_hw_devices() {
    std::vector<std::string> supported_devices;
    
#ifdef _WIN32
    // Priority order for optimal Windows video hardware decoding performance
    const std::vector<std::string> priority_order = {
        "d3d11va", "dxva2", "cuda", "qsv", "vulkan"
    };
    std::cout << "[VMP Engine] Probing active HW Acceleration Engines on Windows..." << std::endl;
#elif defined(__APPLE__)
    // Priority order for optimal macOS video hardware decoding performance (Apple Silicon & Intel Mac)
    const std::vector<std::string> priority_order = {
        "videotoolbox"
    };
    std::cout << "[VMP Engine] Probing active HW Acceleration Engines on macOS..." << std::endl;
#else
    // On Linux with Intel Gen 8/9/9.5 (Kaby Lake, UHD 620), the legacy i965 driver is rock-solid,
    // while the newer intel-media-driver (iHD) causes GPU hangs and total system freezes.
    if (!std::getenv("LIBVA_DRIVER_NAME")) {
        setenv("LIBVA_DRIVER_NAME", "i965", 0);
    }
    // Priority order for optimal Linux video hardware decoding performance
    const std::vector<std::string> priority_order = {
        "vaapi", "cuda", "vulkan", "drm", "qsv", "vdpau"
    };
    std::cout << "[VMP Engine] Probing active HW Acceleration Engines on Linux..." << std::endl;
#endif

    for (const auto& dev_name : priority_order) {
        enum AVHWDeviceType type = av_hwdevice_find_type_by_name(dev_name.c_str());
        if (type != AV_HWDEVICE_TYPE_NONE) {
            AVBufferRef* test_ctx = nullptr;
            int err = av_hwdevice_ctx_create(&test_ctx, type, NULL, NULL, 0);
#ifndef _WIN32
            if (err < 0 && type == AV_HWDEVICE_TYPE_VAAPI) {
                err = av_hwdevice_ctx_create(&test_ctx, type, "/dev/dri/renderD128", NULL, 0);
            }
#endif
            if (err >= 0 && test_ctx != nullptr) {
                supported_devices.push_back(dev_name);
                std::cout << " -> Found Active HW Engine: " << dev_name << std::endl;
                av_buffer_unref(&test_ctx);
            }
        }
    }
    return supported_devices;
}

bool HardwareDecoder::init_hardware_context(AVCodecContext* codec_ctx, enum AVHWDeviceType type) {
#if defined(__linux__)
    if (!std::getenv("LIBVA_DRIVER_NAME")) {
        setenv("LIBVA_DRIVER_NAME", "i965", 0);
    }
#endif
    if (hw_device_ctx || registered_ctx) {
        release();
    }

    int err = av_hwdevice_ctx_create(&hw_device_ctx, type, NULL, NULL, 0);
#ifndef _WIN32
    if (err < 0 && type == AV_HWDEVICE_TYPE_VAAPI) {
        err = av_hwdevice_ctx_create(&hw_device_ctx, type, "/dev/dri/renderD128", NULL, 0);
        if (err < 0) {
            err = av_hwdevice_ctx_create(&hw_device_ctx, type, "/dev/dri/card0", NULL, 0);
        }
    } else if (err < 0 && type == AV_HWDEVICE_TYPE_DRM) {
        err = av_hwdevice_ctx_create(&hw_device_ctx, type, "/dev/dri/renderD128", NULL, 0);
        if (err < 0) {
            err = av_hwdevice_ctx_create(&hw_device_ctx, type, "/dev/dri/card0", NULL, 0);
        }
    }
#endif

    if (err < 0) {
        char errbuf[256];
        av_strerror(err, errbuf, sizeof(errbuf));
        std::cerr << "[VMP HW] Note: HW device " << av_hwdevice_get_type_name(type) 
                  << " not active on current GPU: " << errbuf << std::endl;
        return false;
    }

    active_device_type = type;
    
    if (!codec_ctx || !codec_ctx->codec) {
        release();
        return false;
    }

    // Find hardware pixel format for this config
    for (int i = 0;; i++) {
        const AVCodecHWConfig* config = avcodec_get_hw_config(codec_ctx->codec, i);
        if (!config) {
            std::cerr << "[VMP HW] Decoder " << codec_ctx->codec->name 
                      << " does not support HW device type " << av_hwdevice_get_type_name(type) << std::endl;
            release();
            return false;
        }
        if (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX &&
            config->device_type == type) {
            active_pix_fmt = config->pix_fmt;
            registered_ctx = codec_ctx;
            {
                std::lock_guard<std::mutex> lock(g_hw_fmt_mutex);
                g_hw_pix_fmt_map[codec_ctx] = active_pix_fmt;
            }
            if (codec_ctx->hw_device_ctx) {
                av_buffer_unref(&codec_ctx->hw_device_ctx);
            }
            codec_ctx->hw_device_ctx = av_buffer_ref(hw_device_ctx);
            codec_ctx->get_format = get_hw_format;
            std::cout << "[VMP HW] Successfully attached HW Device: " << av_hwdevice_get_type_name(type) 
                      << " (PixFmt: " << av_get_pix_fmt_name(active_pix_fmt) << ")" << std::endl;
            return true;
        }
    }

    release();
    return false;
}

AVPixelFormat HardwareDecoder::find_best_pixel_format(AVCodecContext* ctx, enum AVHWDeviceType type) {
    (void)type;
    if (ctx && ctx == registered_ctx && active_pix_fmt != AV_PIX_FMT_NONE) {
        return active_pix_fmt;
    }
    std::lock_guard<std::mutex> lock(g_hw_fmt_mutex);
    auto it = g_hw_pix_fmt_map.find(ctx);
    return (it != g_hw_pix_fmt_map.end()) ? it->second : active_pix_fmt;
}
