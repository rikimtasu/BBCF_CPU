// Adapter for unmodified upstream v9 BotNet.cpp; game-free, x86 MSVC.
// Upstream GPL-3.0 sources and license are fetched separately by ghostbot_headless.py.
#include "BotNet.h"
#include <Windows.h>
#include <Psapi.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
struct Row {
    uint32_t reset;
    BotNet::Frame frame;
};

template<class T> void Read(FILE* f, T& value) {
    if (fread(&value, sizeof(value), 1, f) != 1) throw std::runtime_error("truncated probe stream");
}

std::vector<Row> LoadRows(const wchar_t* path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") || !f) throw std::runtime_error("cannot open probe stream");
    try {
        char magic[8];
        uint32_t count;
        Read(f, magic); Read(f, count);
        if (memcmp(magic, "GBPROBE1", 8) || !count || count > 2000000)
            throw std::runtime_error("invalid probe stream header");
        std::vector<Row> rows(count);
        for (auto& r : rows) {
            BotData::Frame base;
            Read(f, r.reset); Read(f, r.frame.selfTime); Read(f, r.frame.oppTime);
            Read(f, base); Read(f, r.frame.ext); Read(f, r.frame.mech); Read(f, r.frame.obj);
            Read(f, r.frame.combo); Read(f, r.frame.victim); Read(f, r.frame.objMore);
            r.frame.self = base.self;
            r.frame.opp = base.opp;
            r.frame.input = (uint8_t)base.selfInput;
            if (r.reset > 1) throw std::runtime_error("invalid reset flag");
        }
        if (!rows[0].reset || fgetc(f) != EOF) throw std::runtime_error("invalid probe boundaries/trailing bytes");
        fclose(f);
        return rows;
    } catch (...) { fclose(f); throw; }
}

struct Result {
    std::vector<uint8_t> inputs;
    std::vector<double> micros;
    int resets = 0;
    int directions[10] = {};
    int buttons[16] = {};
};

Result Run(const BotNet::Model& model, const std::vector<Row>& rows, uint32_t seed) {
    Result result;
    BotNet::State state;
    uint32_t rng = seed;
    result.inputs.reserve(rows.size());
    for (const auto& r : rows) {
        if (r.reset) { state.Reset(model.hidden); ++result.resets; }
        uint8_t input = 0;
        const auto start = Clock::now();
        // Explicit neutral temperatures: this is a component smoke test, not hybrid gameplay.
        BotNet::Step(model, state, r.frame, &input, rng, 1.f, 1.f, 1.f, 1.f, 1.f);
        const auto end = Clock::now();
        result.micros.push_back(std::chrono::duration<double, std::micro>(end - start).count());
        if ((input & 15) < 1 || (input & 15) > 9) throw std::runtime_error("invalid neural input");
        for (const auto& layer : state.h)
            for (float x : layer)
                if (!std::isfinite(x)) throw std::runtime_error("non-finite recurrent state");
        for (float x : state.planNoise)
            if (!std::isfinite(x)) throw std::runtime_error("non-finite plan state");
        result.inputs.push_back(input);
        ++result.directions[input & 15];
        ++result.buttons[input >> 4];
    }
    return result;
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc != 4) throw std::runtime_error("usage: probe model-folder frames-file nonzero-seed");
        BotNet::Model model;
        std::string error;
        if (!BotNet::Load(argv[1], model, error)) throw std::runtime_error(error);
        const auto rows = LoadRows(argv[2]);
        const uint32_t seed = (uint32_t)_wcstoui64(argv[3], nullptr, 10);
        if (!seed) throw std::runtime_error("seed must be nonzero");
        const auto start = Clock::now();
        auto first = Run(model, rows, seed);
        const auto end = Clock::now();
        const auto second = Run(model, rows, seed);
        if (first.inputs != second.inputs) throw std::runtime_error("same-seed inference is not deterministic");
        std::sort(first.micros.begin(), first.micros.end());
        double total = 0;
        for (double us : first.micros) total += us;
        const auto pct = [&](double q) { return first.micros[(size_t)(q * (first.micros.size() - 1))]; };
        PROCESS_MEMORY_COUNTERS memory = {};
        if (!GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
            throw std::runtime_error("cannot measure probe memory");
        printf("{\"frames\":%zu,\"passes\":2,\"seed\":%u,\"resets_per_pass\":%d,"
               "\"valid_inputs\":true,\"finite_state\":true,\"deterministic\":true,"
               "\"architecture\":\"x86\",\"temperatures\":\"all 1.0\","
               "\"first_pass_wall_seconds\":%.6f,\"mean_us\":%.3f,\"p50_us\":%.3f,"
               "\"p95_us\":%.3f,\"p99_us\":%.3f,\"peak_working_set_bytes\":%zu,\"directions\":[",
               rows.size(), seed, first.resets, std::chrono::duration<double>(end - start).count(),
               total / rows.size(), pct(.5), pct(.95), pct(.99), (size_t)memory.PeakWorkingSetSize);
        for (int d = 1; d <= 9; ++d) printf("%s%d", d == 1 ? "" : ",", first.directions[d]);
        printf("],\"button_masks\":[");
        for (int b = 0; b < 16; ++b) printf("%s%d", b == 0 ? "" : ",", first.buttons[b]);
        printf("]}\n");
        return 0;
    } catch (const std::exception& e) {
        fprintf(stderr, "Probe failed: %s\n", e.what());
        return 1;
    }
}
