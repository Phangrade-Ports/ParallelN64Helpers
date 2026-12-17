#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
#include <wincodec.h>
#include <wrl/client.h>
#include <libretro.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;
using namespace std;
using Microsoft::WRL::ComPtr;
static void require(bool ok, const string &msg) { if (!ok) throw runtime_error(msg); }

static vector<uint32_t> pixels;
static unsigned width, height;
static bool vulkan;
#include "vulkan_capture.h"

static void savePng(const fs::path &path) {
    require(!pixels.empty(), "No video yet at " + path.string());
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    GUID format = GUID_WICPixelFormat32bppBGRA;
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
            SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
            SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(width, height)) &&
            SUCCEEDED(frame->SetPixelFormat(&format)) &&
            (format == GUID_WICPixelFormat32bppBGR || format == GUID_WICPixelFormat32bppBGRA) &&
            SUCCEEDED(frame->WritePixels(height, width*4, width*height*4, (BYTE*)pixels.data())) &&
            SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit()), "PNG error: " + path.string());
}

static void video(const void *data, unsigned w, unsigned h, size_t pitch) {
    if (!data) return; // libretro duplicate frame
    require(w && h && w <= 8192 && h <= 8192, "Invalid video dimensions");
    width = w;
    height = h;
    pixels.resize(size_t(w)*h);
    if (data == RETRO_HW_FRAME_BUFFER_VALID) {
        require(vulkan, "Unexpected hardware frame");
        vkhost::readFrame();
    } else {
        require(!vulkan && pitch >= 4*w, "Unexpected software video format");
        for (unsigned y=0; y<h; ++y)
            memcpy(&pixels[y*w], (const char*)data + y*pitch, 4*w);
    }
    for (auto &p : pixels) p |= 0xff000000;
}

static ofstream wav;
static uint32_t rate, pcmBytes;
static size_t audio(const int16_t *p, size_t n) {
    if (wav.is_open() && n) {
        require(n <= (UINT32_MAX-36-pcmBytes)/4, "PCM exceeds RIFF size limit");
        wav.write((const char*)p, 4*n);
        pcmBytes += uint32_t(4*n);
    }
    return n;
}
static void setRate(double hz) {
    uint32_t next = uint32_t(lround(hz));
    if (rate != next) {
        cerr << "Audio " << setprecision(12) << hz << " Hz at PCM frame " << pcmBytes/4 << '\n';
        rate = next;
    }
}
static void finishWav() {
    require(rate > 0, "Invalid WAV rate");
    const uint32_t header[] = {0x46464952, pcmBytes+36, 0x45564157, 0x20746d66, 16,
        0x00020001, rate, rate*4, 0x00100004, 0x61746164, pcmBytes};
    wav.seekp(0);
    wav.write((const char*)header, sizeof header);
    wav.close();
    require(bool(wav), "WAV write failed");
}

struct Pad { uint16_t buttons = 0; int16_t x = 0, y = 0; };
static Pad pad;
static int16_t input(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port) return 0;
    if (device == RETRO_DEVICE_JOYPAD) {
        if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return (int16_t)pad.buttons;
        return id < 16 && (pad.buttons & (1u<<id));
    }
    if (device == RETRO_DEVICE_ANALOG && index == RETRO_DEVICE_INDEX_ANALOG_LEFT && id < 2)
        return id ? pad.y : pad.x;
    return 0;
}
static unsigned positive(const string &s) {
    unsigned n = 0;
    auto r = from_chars(s.data(), s.data()+s.size(), n);
    require(r.ec == errc() && r.ptr == s.data()+s.size() && n && n < UINT_MAX, "Invalid number: " + s);
    return n;
}
static map<unsigned,Pad> loadInputs(const fs::path &path, unsigned frames) {
    // Order is libretro joypad ID, using parallel-n64-alt-map.
    const vector<string> names{"A","B","L","START","UP","DOWN","LEFT","RIGHT",
                               "CDOWN","CUP","CLEFT","CRIGHT","Z","R"};
    map<unsigned,Pad> script;
    ifstream f(path);
    require(bool(f), "Cannot open inputs");
    for (string line; getline(f,line);) {
        istringstream row(line.substr(0,line.find('#')));
        string token;
        if (!(row >> token)) continue;
        unsigned n = positive(token);
        int x=0, y=0;
        require(n <= frames && !script.count(n) && (row >> x >> y) &&
                x >= -32767 && x <= 32767 && y >= -32767 && y <= 32767, "Invalid input: " + line);
        Pad &state = script[n];
        state.x = (int16_t)x;
        state.y = (int16_t)-y;
        while (row >> token) {
            auto it = find(names.begin(), names.end(), token);
            require(it != names.end(), "Unknown button: " + token);
            state.buttons |= uint16_t(1u << (it-names.begin()));
        }
    }
    return script;
}

static map<string,string> opts;
static string systemDir;
static bool gfxRead, shutdownRequested;
static void coreLog(retro_log_level level, const char *fmt, ...) {
    if (level < RETRO_LOG_INFO) return;
    va_list args;
    va_start(args,fmt);
    vfprintf(stderr,fmt,args);
    va_end(args);
}
static map<string,string> overrides;
static bool environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char**)data = systemDir.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((retro_log_callback*)data)->log = coreLog; return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool*)data = true; return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_GEOMETRY: return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *(unsigned*)data == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
        setRate(((retro_system_av_info*)data)->timing.sample_rate); return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *(unsigned*)data = 2; return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL: {
        auto defs = cmd == RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2
            ? (retro_core_options_v2*)data : ((retro_core_options_v2_intl*)data)->us;
        for (auto p=defs->definitions; p->key; ++p)
            if (p->default_value) opts.emplace(p->key,p->default_value);
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto var = (retro_variable*)data;
        auto it = opts.find(var->key);
        var->value = it == opts.end() ? nullptr : it->second.c_str();
        if (!strcmp(var->key,"parallel-n64-gfxplugin")) gfxRead = true;
        return var->value != nullptr;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool*)data = false; return true;
    case RETRO_ENVIRONMENT_SHUTDOWN: shutdownRequested = true; return true;
    default: return vulkan && vkhost::environment(cmd,data);
    }
}

static string sha256(vector<char> &bytes) {
    UCHAR digest[32];
    require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)bytes.data(),
                       (ULONG)bytes.size(), digest, sizeof digest) == 0, "SHA-256 failed");
    string result;
    for (unsigned b : digest) {
        const char *hex = "0123456789abcdef";
        result += hex[b>>4];
        result += hex[b&15];
    }
    return result;
}

int main(int argc, char **argv) try {
    wchar_t exe[32768];
    DWORD length = GetModuleFileNameW(nullptr,exe,32768);
    require(length && length < 32768, "Cannot resolve executable location");
    fs::path base = fs::path(exe).parent_path();
    fs::path core = base/"cores"/"parallel_n64_libretro.dll", rom, out=".", inputs, sound;
    unsigned frames = 0;
    set<unsigned> shots;
    string gfx = "angrylion";
    bool repair = false;
    for (int i=1; i<argc; ++i) {
        string arg = argv[i];
        if (arg=="--repair-stadium") { repair = true; continue; }
        if (arg=="--set") {
            require(i+1 < argc, "--set needs key=value");
            string kv = argv[++i];
            auto eq = kv.find('=');
            require(eq != string::npos && eq > 0, "--set needs key=value");
            overrides[kv.substr(0,eq)] = kv.substr(eq+1);
            continue;
        }
        if (arg=="--help") {
            cout << "parallel_headless --rom cart.z64 --frames N [--core DLL] [--gfx angrylion|parallel]\n"
                    "  [--shot-frames 60,120 --out-dir DIR] [--wav PATH] [--inputs PATH] [--repair-stadium] [--set core-option=value]\n";
            return 0;
        }
        require(i+1 < argc, "Missing value: " + arg);
        string value = argv[++i];
        if (arg=="--core") core = value;
        else if (arg=="--rom") rom = value;
        else if (arg=="--frames") frames = positive(value);
        else if (arg=="--out-dir") out = value;
        else if (arg=="--wav") sound = value;
        else if (arg=="--inputs") inputs = value;
        else if (arg=="--gfx") gfx = value;
        else if (arg=="--shot-frames") {
            require(!value.empty() && value.back()!=',', "Invalid shot list");
            istringstream list(value);
            for (string n; getline(list,n,',');) shots.insert(positive(n));
        } else throw runtime_error("Unknown argument: " + arg);
    }
    require(frames && !rom.empty(), "--rom and --frames required");
    require(shots.empty() || *shots.rbegin() <= frames, "Shot exceeds frame count");
    require(gfx=="angrylion" || gfx=="parallel", "Invalid --gfx");
    vulkan = gfx=="parallel";
    opts = {{"parallel-n64-gfxplugin",gfx},{"parallel-n64-rspplugin","parallel"},
            {"parallel-n64-alt-map","enabled"},{"parallel-n64-angrylion-multithread","off"},
            {"parallel-n64-parallel-rdp-synchronous","enabled"},
            {"parallel-n64-send_allist_to_hle_rsp","disabled"},
            // Maximum accuracy, no speed shortcuts: Angrylion synchronises with RDRAM at the
            // strictest level, PI DMA length follows the PI registers, and the pure interpreter
            // replaces the dynarec so guest timing does not depend on recompiler cycle estimates.
            {"parallel-n64-angrylion-sync","High"},{"parallel-n64-dma-timing","registers"},
            {"parallel-n64-cpucore","pure_interpreter"}};
    for (auto &kv : overrides) opts[kv.first] = kv.second;
    map<unsigned,Pad> script;
    if (!inputs.empty()) script = loadInputs(inputs,frames);
    ifstream file(rom,ios::binary|ios::ate);
    require(file && file.tellg() >= 4096 && file.tellg() <= 512*1024*1024, "Cannot read ROM or invalid size");
    vector<char> bytes(static_cast<size_t>(file.tellg()));
    file.seekg(0);
    require(bool(file.read(bytes.data(),bytes.size())), "ROM read failed");
    if (repair || bytes.size()==33554432) {
        bool damaged = sha256(bytes)=="fad992120c1eecb1544d8141b71c71b3d98e1b2af50c1b895a233c4f6f00861c";
        require(!damaged || repair, "Known damaged Stadium dump hangs at boot. Use --repair-stadium for in-memory recovery.");
        require(!repair || damaged, "--repair-stadium requires the exact damaged Wave2 dump");
        if (repair) {
            bytes[0xa5766] ^= 1;
            require(sha256(bytes)=="502f6082a6436012a8b61419435dec1388869a90ed870e87e2d7bee88f831519",
                    "Stadium recovery verification failed");
            cerr << "Corrected Stadium byte 0xA5766 in memory only (00 -> 01)\n";
        }
    }
    retro_game_info game{nullptr,bytes.data(),bytes.size(),nullptr};
    systemDir = (base/"system").string();
    fs::create_directories(systemDir);
    fs::create_directories(out);
    if (!sound.empty()) {
        if (sound.has_parent_path()) fs::create_directories(sound.parent_path());
        wav.open(sound,ios::binary);
        require(bool(wav), "Cannot create WAV");
        wav.write(string(44,0).data(),44);
    }
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)), "COM failed");
    HMODULE dll = LoadLibraryW(fs::absolute(core).c_str());
    require(dll != nullptr, "LoadLibrary failed: " + to_string(GetLastError()));
#define API(name) auto name = reinterpret_cast<decltype(&retro_##name)>(GetProcAddress(dll,"retro_" #name)); require(name != nullptr, "Missing retro_" #name)
    API(api_version); API(get_system_info); API(set_environment); API(set_video_refresh);
    API(set_audio_sample); API(set_audio_sample_batch); API(set_input_poll); API(set_input_state);
    API(init); API(load_game); API(get_system_av_info); API(set_controller_port_device);
    API(run); API(unload_game); API(deinit);
#undef API
    require(api_version() == RETRO_API_VERSION, "Incompatible libretro API");
    retro_system_info info{};
    get_system_info(&info);
    cerr << info.library_name << " " << info.library_version << " gfx=" << gfx << '\n';
    set_environment(environment);
    set_video_refresh(video);
    set_audio_sample([](int16_t l,int16_t r){int16_t p[]={l,r}; audio(p,1);});
    set_audio_sample_batch(audio);
    set_input_poll([](){});
    set_input_state(input);
    init();
    require(load_game(&game), "Core rejected ROM or graphics driver");
    require(gfxRead, "Core did not query ParaLLEl-N64 RDP selection");
    if (vulkan) vkhost::start();
    set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    for (unsigned i=1;i<4;++i) set_controller_port_device(i,RETRO_DEVICE_NONE);
    retro_system_av_info av{};
    get_system_av_info(&av);
    setRate(av.timing.sample_rate);
    // A duplicate before the first scanout displays the cleared framebuffer.
    width = av.geometry.base_width;
    height = av.geometry.base_height;
    require(width && height && width<=8192 && height<=8192, "Invalid initial geometry");
    pixels.assign(size_t(width)*height, 0xff000000);
    for (unsigned n=1; n<=frames; ++n) {
        auto it = script.find(n);
        if (it != script.end()) pad = it->second;
        run();
        require(!shutdownRequested, "Core requested shutdown");
        if (shots.count(n)) savePng(out/("frame_"+to_string(n)+".png"));
    }
    if (wav.is_open()) finishWav();
    get_system_av_info(&av);
    unload_game();
    if (vulkan) vkhost::stop();
    deinit();
    CoUninitialize();
    cout << "frames=" << frames << " shots=" << shots.size() << " fps=" << av.timing.fps
         << " pcm_frames=" << pcmBytes/4 << " sample_rate=" << rate << '\n';
    return 0;
} catch (const exception &e) {
    cerr << "Error: " << e.what() << '\n';
    return 1;
}
