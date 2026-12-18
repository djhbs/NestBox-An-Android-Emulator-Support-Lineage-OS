#include "aaudio_backend.h"

#include <aaudio/AAudio.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace vine::pa {

namespace {

aaudio_format_t aaudio_format(uint8_t format) {
    switch (format) {
    case kS16le: return AAUDIO_FORMAT_PCM_I16;
    case kFloat32le: return AAUDIO_FORMAT_PCM_FLOAT;
    default: return AAUDIO_FORMAT_INVALID;
    }
}

// The guest's mic stream may ask for a sample format AAudio cannot open
// (e.g. S32LE). We always capture the host mic as S16 and convert to the
// guest's requested format here, so voice reaches the guest regardless.
static void put_le32(uint8_t* d, uint32_t v) {
    d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); d[2] = (uint8_t)(v >> 16); d[3] = (uint8_t)(v >> 24);
}
static void put_be32(uint8_t* d, uint32_t v) {
    d[0] = (uint8_t)(v >> 24); d[1] = (uint8_t)(v >> 16); d[2] = (uint8_t)(v >> 8); d[3] = (uint8_t)v;
}
static void convert_from_s16(uint8_t fmt, const int16_t* src, size_t samples, uint8_t* dst) {
    for (size_t i = 0; i < samples; i++) {
        const int32_t s = src[i];
        const int32_t w = s << 16;
        switch (fmt) {
        case kS16le: dst[i*2] = (uint8_t)s; dst[i*2+1] = (uint8_t)(s >> 8); break;
        case kS16be: dst[i*2] = (uint8_t)(s >> 8); dst[i*2+1] = (uint8_t)s; break;
        case kS32le: put_le32(dst + i*4, (uint32_t)w); break;
        case kS32be: put_be32(dst + i*4, (uint32_t)w); break;
        case kS24_32le: put_le32(dst + i*4, (uint32_t)w); break;
        case kS24_32be: put_be32(dst + i*4, (uint32_t)w); break;
        case kS24le: { const uint32_t u = (uint32_t)(s << 8); dst[i*3] = (uint8_t)u; dst[i*3+1] = (uint8_t)(u >> 8); dst[i*3+2] = (uint8_t)(u >> 16); break; }
        case kS24be: { const uint32_t u = (uint32_t)(s << 8); dst[i*3] = (uint8_t)(u >> 16); dst[i*3+1] = (uint8_t)(u >> 8); dst[i*3+2] = (uint8_t)u; break; }
        case kFloat32le: { const float f = s / 32768.0f; uint32_t u; memcpy(&u, &f, 4); put_le32(dst + i*4, u); break; }
        case kFloat32be: { const float f = s / 32768.0f; uint32_t u; memcpy(&u, &f, 4); put_be32(dst + i*4, u); break; }
        case kU8: dst[i] = (uint8_t)((s >> 8) + 128); break;
        default: dst[i*2] = (uint8_t)s; dst[i*2+1] = (uint8_t)(s >> 8); break;
        }
    }
}

// Bypass tap on the playback path: records exactly the system audio that is
// about to be played (never the microphone). A dedicated writer thread keeps
// disk I/O off the real-time audio callback so headphone playback is untouched.
class WavRecorder {
public:
    static WavRecorder& instance() {
        static WavRecorder inst;
        return inst;
    }

    void configure(const SampleSpec& ss) {
        if (ss.format != kS16le) return;
        std::lock_guard<std::mutex> lock(mu_);
        if (configured_) return;
        configured_ = true;
        spec_ = ss;
        const char* env = getenv("VINE_REC");
        if (env && *env) {
            fixed_path_ = env;
        } else {
            char dir[512];
            ssize_t n = readlink("/proc/self/cwd", dir, sizeof(dir) - 1);
            std::string base = (n > 0) ? std::string(dir, (size_t)n) : std::string(".");
            rec_dir_ = base + "/rec";
            mkdir(rec_dir_.c_str(), 0777);
        }
        writer_ = std::thread([this] { run(); });
    }

    void feed(const uint8_t* data, size_t bytes) {
        std::lock_guard<std::mutex> lock(mu_);
        if (!configured_ || !bytes) return;
        if (!running_) {
            if (stop_flag()) return;
            open_file();
            if (!file_) return;
        }
        if (buf_.size() - buf_len_ < bytes) {
            dropped_ += bytes;
            return;
        }
        memcpy(buf_.data() + buf_len_, data, bytes);
        buf_len_ += bytes;
        data_bytes_ += bytes;
        cv_.notify_one();
    }

    ~WavRecorder() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!configured_) return;
            quit_ = true;
        }
        cv_.notify_all();
        if (writer_.joinable()) writer_.join();
        close_file();
    }

private:
    WavRecorder() : buf_(kCap) {}

    bool stop_flag() const {
        if (!fixed_path_.empty()) return access((fixed_path_ + ".stop").c_str(), F_OK) == 0;
        return access((rec_dir_ + "/STOP").c_str(), F_OK) == 0;
    }

    void open_file() {
        std::string path;
        if (!fixed_path_.empty()) {
            path = fixed_path_;
        } else {
            time_t now = time(nullptr);
            struct tm tmv;
            localtime_r(&now, &tmv);
            char name[64];
            snprintf(name, sizeof(name), "/hello_%04d%02d%02d_%02d%02d%02d.wav",
                     tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                     tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
            path = rec_dir_ + name;
        }
        file_ = fopen(path.c_str(), "wb");
        if (!file_) return;
        path_ = path;
        data_bytes_ = 0;
        buf_len_ = 0;
        write_header(0);
        running_ = true;
        cv_.notify_one();
    }

    void close_file() {
        if (!file_) return;
        write_header((uint32_t)data_bytes_);
        fclose(file_);
        file_ = nullptr;
        running_ = false;
    }

    void run() {
        std::vector<uint8_t> tmp(65536);
        unsigned idle = 0;
        unsigned flush_tick = 0;
        for (;;) {
            size_t take = 0;
            bool do_stop = false;
            bool do_flush = false;
            {
                std::unique_lock<std::mutex> lock(mu_);
                cv_.wait_for(lock, std::chrono::milliseconds(200),
                             [this] { return quit_ || buf_len_ > 0; });
                take = buf_len_ < tmp.size() ? buf_len_ : tmp.size();
                if (take) {
                    memcpy(tmp.data(), buf_.data(), take);
                    memmove(buf_.data(), buf_.data() + take, buf_len_ - take);
                    buf_len_ -= take;
                }
                if (++idle >= 5) {
                    idle = 0;
                    if (running_ && stop_flag()) do_stop = true;
                }
                if (running_ && ++flush_tick >= 25) {
                    flush_tick = 0;
                    do_flush = true;
                }
                if (!take && quit_ && !running_) break;
            }
            if (take && file_) fwrite(tmp.data(), 1, take, file_);
            if (do_flush && file_) {
                fflush(file_);
                std::lock_guard<std::mutex> lock(mu_);
                if (file_) write_header((uint32_t)data_bytes_);
            }
            if (do_stop) {
                std::lock_guard<std::mutex> lock(mu_);
                close_file();
            }
        }
        std::lock_guard<std::mutex> lock(mu_);
        close_file();
    }

    void put32(uint32_t v) {
        uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
        fwrite(b, 1, 4, file_);
    }
    void put16(uint16_t v) {
        uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
        fwrite(b, 1, 2, file_);
    }

    void write_header(uint32_t data_bytes) {
        if (!file_) return;
        const long end = ftell(file_);
        fseek(file_, 0, SEEK_SET);
        const uint16_t channels = spec_.channels;
        const uint32_t rate = spec_.rate;
        const uint16_t block = channels * 2;
        fwrite("RIFF", 1, 4, file_);
        put32(36 + data_bytes);
        fwrite("WAVE", 1, 4, file_);
        fwrite("fmt ", 1, 4, file_);
        put32(16);
        put16(1);
        put16(channels);
        put32(rate);
        put32(rate * block);
        put16(block);
        put16(16);
        fwrite("data", 1, 4, file_);
        put32(data_bytes);
        if (end > 44) fseek(file_, end, SEEK_SET);
    }

    static constexpr size_t kCap = 8u * 1024 * 1024;
    std::mutex mu_;
    std::condition_variable cv_;
    std::vector<uint8_t> buf_;
    size_t buf_len_ = 0;
    uint64_t data_bytes_ = 0;
    uint64_t dropped_ = 0;
    bool configured_ = false;
    bool running_ = false;
    bool quit_ = false;
    SampleSpec spec_;
    std::string path_;
    std::string fixed_path_;
    std::string rec_dir_;
    FILE* file_ = nullptr;
    std::thread writer_;
};

class AAudioDevice : public Device {
public:
    AAudioDevice(bool input, const SampleSpec& ss, Backend::Pull pull, Backend::Push push,
                 std::function<void(const std::string&)> log)
        : input_(input), ss_(ss), pull_(std::move(pull)), push_(std::move(push)), log_(std::move(log)) {}

    ~AAudioDevice() override {
        {
            std::lock_guard<std::mutex> lock(mu_);
            quit_ = true;
        }
        cv_.notify_all();
        if (supervisor_.joinable()) supervisor_.join();
        close_stream();
    }

    bool start() {
        if (!open_stream()) return false;
        // Reopens the stream after a disconnect; AAudio forbids doing it
        // from its own callbacks
        supervisor_ = std::thread([this] {
            std::unique_lock<std::mutex> lock(mu_);
            for (;;) {
                cv_.wait(lock, [this] { return quit_ || reopen_; });
                if (quit_) return;
                reopen_ = false;
                lock.unlock();
                close_stream();
                if (!open_stream()) log_("cannot reopen the host audio stream");
                lock.lock();
            }
        });
        return true;
    }

private:
    static aaudio_data_callback_result_t on_data(AAudioStream*, void* user, void* audio, int32_t frames) {
        auto* d = static_cast<AAudioDevice*>(user);
        if (d->input_) {
            const size_t samples = (size_t)frames * d->ss_.channels;
            if (d->ss_.format == kS16le) {
                d->push_(static_cast<const uint8_t*>(audio), samples * 2);
            } else {
                d->conv_.resize(samples * sample_size(d->ss_.format));
                convert_from_s16(d->ss_.format, static_cast<const int16_t*>(audio), samples, d->conv_.data());
                d->push_(d->conv_.data(), d->conv_.size());
            }
        } else {
            const size_t bytes = (size_t)frames * frame_size(d->ss_);
            d->pull_(static_cast<uint8_t*>(audio), bytes);
        }
        if (!d->input_) {
            const size_t bytes = (size_t)frames * frame_size(d->ss_);
            int16_t peak = 0;
            const int16_t* p = static_cast<const int16_t*>(audio);
            for (size_t i = 0; i < bytes / 2; i++) {
                int16_t v = p[i] < 0 ? -p[i] : p[i];
                if (v > peak) peak = v;
            }
            d->pull_peak_ = peak;
            d->pull_calls_++;
            WavRecorder::instance().feed(static_cast<const uint8_t*>(audio), bytes);
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    static void on_error(AAudioStream*, void* user, aaudio_result_t error) {
        auto* d = static_cast<AAudioDevice*>(user);
        if (error != AAUDIO_ERROR_DISCONNECTED) return;
        {
            std::lock_guard<std::mutex> lock(d->mu_);
            d->reopen_ = true;
        }
        d->cv_.notify_all();
    }

    bool open_stream() {
        AAudioStreamBuilder* b = nullptr;
        if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return false;
        AAudioStreamBuilder_setDirection(b, input_ ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setSampleRate(b, (int32_t)ss_.rate);
        AAudioStreamBuilder_setChannelCount(b, ss_.channels);
        AAudioStreamBuilder_setFormat(b, input_ ? AAUDIO_FORMAT_PCM_I16 : aaudio_format(ss_.format));
        AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
        if (input_) {
            AAudioStreamBuilder_setInputPreset(b, AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION);
        } else {
            AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
            AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
        }
        // Small bursts: the guest's HAL keeps only ~21 ms queued, and a
        // pull bigger than that underruns it every time
        if (!input_) AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setDataCallback(b, on_data, this);
        AAudioStreamBuilder_setErrorCallback(b, on_error, this);
        AAudioStream* s = nullptr;
        aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
        AAudioStreamBuilder_delete(b);
        if (r == AAUDIO_OK) {
            r = AAudioStream_requestStart(s);
            if (r != AAUDIO_OK) AAudioStream_close(s);
        }
        if (r == AAUDIO_OK && !input_) {
            WavRecorder::instance().configure(ss_);
            log_("AAudio output: usage=" + std::to_string(AAudioStream_getUsage(s)) +
                 " content=" + std::to_string(AAudioStream_getContentType(s)) +
                 " perf=" + std::to_string(AAudioStream_getPerformanceMode(s)) +
                 " sharing=" + std::to_string(AAudioStream_getSharingMode(s)));
            std::thread([this, s] {
                for (int i = 0; i < 6; i++) {
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                    if (stream_ != s) return;
                    log_("AAudio pull: calls=" + std::to_string(pull_calls_) +
                         " peak=" + std::to_string(pull_peak_) +
                         " state=" + std::to_string(AAudioStream_getState(s)) +
                         " xrun=" + std::to_string(AAudioStream_getXRunCount(s)));
                }
            }).detach();
        }
        if (r != AAUDIO_OK) {
            log_(std::string("AAudio ") + (input_ ? "input" : "output") + ": " + AAudio_convertResultToText(r));
            return false;
        }
        std::lock_guard<std::mutex> lock(stream_mu_);
        stream_ = s;
        return true;
    }

    void close_stream() {
        std::lock_guard<std::mutex> lock(stream_mu_);
        if (!stream_) return;
        AAudioStream_requestStop(stream_);
        AAudioStream_close(stream_);
        stream_ = nullptr;
    }

    const bool input_;
    std::atomic<int> pull_peak_{0};
    std::atomic<uint64_t> pull_calls_{0};
    std::vector<uint8_t> conv_;
    const SampleSpec ss_;
    Backend::Pull pull_;
    Backend::Push push_;
    std::function<void(const std::string&)> log_;
    std::mutex stream_mu_;
    AAudioStream* stream_ = nullptr;
    std::mutex mu_;
    std::condition_variable cv_;
    bool quit_ = false, reopen_ = false;
    std::thread supervisor_;
};

} // namespace

std::unique_ptr<Device> AAudioBackend::open_output(const SampleSpec& ss, Pull pull) {
    if (aaudio_format(ss.format) != AAUDIO_FORMAT_INVALID) {
        auto d = std::make_unique<AAudioDevice>(false, ss, pull, nullptr, log_);
        if (d->start()) return d;
    } else {
        log_("no AAudio format for " + std::to_string(ss.format) + "; output dropped");
    }
    return clock_.open_output(ss, std::move(pull));
}

std::unique_ptr<Device> AAudioBackend::open_input(const SampleSpec& ss, Push push) {
    if (sample_size(ss.format) != 0) {
        auto d = std::make_unique<AAudioDevice>(true, ss, nullptr, push, log_);
        if (d->start()) return d;
    }
    log_("capturing silence");
    return clock_.open_input(ss, std::move(push));
}

} // namespace vine::pa
