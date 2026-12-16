// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include "core/libraries/error_codes.h"
#include "core/libraries/ngs2/ngs2_error.h"
#include "core/libraries/ngs2/ngs2_runtime.h"

namespace Libraries::Ngs2 {

namespace {

constexpr u32 MaxWaveformBlocks = 16;

// Sony PS4 / PS Vita HE-VAG (High-Efficiency VAG) 128 4-tap IIR filter table.
// Indices 0..4 match classic PS1/PS2/PSP VAG (with hist3/hist4 coefficients = 0).
constexpr float kHevagCoefs[128][4] = {
    { 0.0f,          0.0f,          0.0f,          0.0f         },
    { 0.9375f,       0.0f,          0.0f,          0.0f         },
    { 1.796875f,    -0.8125f,       0.0f,          0.0f         },
    { 1.53125f,     -0.859375f,     0.0f,          0.0f         },
    { 1.90625f,     -0.9375f,       0.0f,          0.0f         },
    { 1.7982178f,   -0.86169434f,   0.0f,          0.0f         },
    { 1.770874f,    -0.89916992f,   0.0f,          0.0f         },
    { 1.6992188f,   -0.91821289f,   0.0f,          0.0f         },
    { 1.6031494f,   -0.9375f,       0.0f,          0.0f         },
    { 1.4682617f,   -0.9375f,       0.0f,          0.0f         },
    { 1.3139648f,   -0.9375f,       0.0f,          0.0f         },
    { 1.1424561f,   -0.9375f,       0.0f,          0.0f         },
    { 0.95605469f,  -0.9375f,       0.0f,          0.0f         },
    { 0.75695801f,  -0.9375f,       0.0f,          0.0f         },
    { 0.54785156f,  -0.9375f,       0.0f,          0.0f         },
    { 0.33166504f,  -0.9375f,       0.0f,          0.0f         },
    { 0.11108398f,  -0.9375f,       0.0f,          0.0f         },
    {-0.11108398f,  -0.9375f,       0.0f,          0.0f         },
    {-0.33166504f,  -0.9375f,       0.0f,          0.0f         },
    {-0.54785156f,  -0.9375f,       0.0f,          0.0f         },
    {-0.75695801f,  -0.9375f,       0.0f,          0.0f         },
    {-0.95605469f,  -0.9375f,       0.0f,          0.0f         },
    {-1.1424561f,   -0.9375f,       0.0f,          0.0f         },
    {-1.3139648f,   -0.9375f,       0.0f,          0.0f         },
    {-1.4682617f,   -0.9375f,       0.0f,          0.0f         },
    {-1.6031494f,   -0.9375f,       0.0f,          0.0f         },
    {-1.6992188f,   -0.91821289f,   0.0f,          0.0f         },
    {-1.770874f,    -0.89916992f,   0.0f,          0.0f         },
    {-1.7982178f,   -0.86169434f,   0.0f,          0.0f         },
    { 0.65625f,     -1.125f,        0.40625f,     -0.375f       },
    {-0.78125f,     -0.875f,       -0.40625f,     -0.28125f     },
    {-1.28125f,     -0.90625f,     -0.4375f,      -0.125f       },
    {-0.020385742f, -0.33227539f,  -0.060302734f, -0.066040039f },
    {-0.90698242f,  -0.27111816f,  -0.28051758f,   0.051757812f },
    {-0.97668457f,  -0.38647461f,  -0.34350586f,   0.03527832f  },
    { 0.73461914f,  -0.57983398f,   0.32336426f,  -0.15844727f  },
    { 0.46362305f,  -0.84790039f,   0.47302246f,  -0.1484375f   },
    {-1.0054932f,   -0.31689453f,  -0.25280762f,   0.027709961f },
    { 1.1229248f,    0.24194336f,  -0.16870117f,  -0.28271484f  },
    { 1.5894775f,   -0.37158203f,  -0.46289062f,   0.15466309f  },
    { 1.6005859f,   -0.54772949f,  -0.2746582f,    0.20324707f  },
    {-0.20361328f,  -0.45703125f,  -0.78808594f,   0.10253906f  },
    { 0.95446777f,  -0.52832031f,   0.25769043f,  -0.061767578f },
    { 1.168335f,    -0.16308594f,  -0.092407227f,  0.059448242f },
    { 1.2246094f,   -0.31274414f,   0.036621094f,  0.024291992f },
    {-0.57922363f,  -0.50317383f,  -0.66967773f,  -0.18225098f  },
    {-0.71972656f,   0.2902832f,   -0.58435059f,  -0.84802246f  },
    {-0.14562988f,  -1.112915f,    -0.15100098f,  -0.38012695f  },
    { 0.33972168f,  -0.86767578f,  -0.19226074f,  -0.17663574f  },
    {-0.89526367f,  -0.25170898f,  -0.27001953f,   0.054443359f },
    { 0.7479248f,   -0.3145752f,   -0.038452148f, -0.0021972656f},
    { 1.1544189f,   -0.22680664f,   0.012451172f,  0.031494141f },
    { 0.96142578f,  -0.54724121f,   0.25952148f,  -0.065673828f },
    {-0.87548828f,  -0.21911621f,  -0.25256348f,   0.058837891f },
    {-0.89819336f,  -0.2565918f,   -0.27258301f,   0.053710938f },
    {-1.1193848f,   -0.42834473f,  -0.32641602f,  -0.047729492f },
    {-0.32202148f,  -0.32312012f,  -0.23547363f,  -0.1998291f   },
    { 0.2286377f,    1.1209717f,    0.22705078f,  -0.70141602f  },
    { 1.1247559f,    0.22692871f,  -0.13720703f,  -0.29626465f  },
    { 1.6118164f,   -0.36767578f,  -0.50524902f,   0.16723633f  },
    { 1.5181885f,   -0.58496094f,  -0.03125f,      0.075927734f },
    {-0.32385254f,  -0.13964844f,  -0.38842773f,  -0.83959961f  },
    { 1.1390381f,   -0.12792969f,  -0.10107422f,   0.061889648f },
    { 0.20043945f,  -0.075683594f, -0.11547852f,  -0.51623535f  },
    { 0.51831055f,  -0.92590332f,  -0.065063477f, -0.27575684f  },
    {-1.097168f,    -0.47497559f,  -0.34265137f,   0.0053710938f},
    {-0.31274414f,  -0.3338623f,   -0.21118164f,  -0.23181152f  },
    { 0.38842773f,  -0.058959961f, -0.087158203f, -0.17346191f  },
    { 0.96887207f,  -0.46923828f,   0.34436035f,  -0.12438965f  },
    { 1.229126f,    -0.31848145f,   0.038330078f,  0.023803711f },
    { 1.0253906f,   -0.40246582f,   0.18933105f,  -0.018920898f },
    {-1.0411377f,   -0.33874512f,  -0.296875f,    -0.041015625f },
    { 1.1568604f,   -0.22973633f,   0.013183594f,  0.03125f     },
    { 0.0091552734f,-0.27355957f,  -0.036376953f, -0.84680176f  },
    {-1.1160889f,   -0.5078125f,   -0.36169434f,   0.00061035156f},
    {-0.88745117f,  -0.23901367f,  -0.26318359f,   0.056152344f },
    {-0.33447266f,   0.45715332f,   0.72460938f,  -0.13293457f  },
    { 1.0977783f,    0.23779297f,  -0.083374023f, -0.33007812f  },
    { 1.5992432f,   -0.34606934f,  -0.47045898f,   0.12878418f  },
    { 1.164917f,    -0.23937988f,   0.015869141f,  0.030517578f },
    { 0.64355469f,  -0.52124023f,   0.38134766f,  -0.38537598f  },
    {-0.93945312f,  -0.41296387f,  -0.3548584f,   -0.055664062f },
    { 0.89221191f,   0.3079834f,    0.052978516f, -0.30041504f  },
    { 1.2542725f,   -0.34997559f,   0.047729492f,  0.020996094f },
    { 1.3354492f,   -0.45422363f,   0.081176758f,  0.01184082f  },
    { 0.0029296875f,-0.037841797f, -0.15405273f,   0.0390625f   },
    {-0.99145508f,  -0.29431152f,  -0.28210449f,  -0.033081055f },
    {-1.0389404f,   -0.37438965f,  -0.28527832f,   0.019897461f },
    { 0.039794922f, -0.46948242f,   0.051147461f, -0.1138916f   },
    { 1.0858154f,    0.26782227f,  -0.066040039f, -0.3515625f   },
    { 1.4737549f,   -0.22900391f,  -0.24621582f,  -0.073364258f },
    { 1.0655518f,   -0.41784668f,   0.2043457f,   -0.020629883f },
    { 1.5808105f,   -0.46960449f,  -0.36706543f,   0.23754883f  },
    { 1.2253418f,   -0.3137207f,    0.036865234f,  0.024169922f },
    { 1.1456299f,   -0.33654785f,   0.12304688f,   0.0050048828f},
    {-0.57617188f,  -0.61108398f,  -0.34814453f,  -0.14172363f  },
    { 0.96057129f,  -0.52807617f,   0.26062012f,  -0.061157227f },
    { 0.29907227f,  -1.0494385f,    0.15856934f,  -0.33935547f  },
    { 1.2441406f,   -0.33728027f,   0.043945312f,  0.022094727f },
    { 1.3809814f,   -0.51428223f,   0.10168457f,   0.0064697266f},
    { 1.239502f,    -0.33154297f,   0.042114258f,  0.022583008f },
    { 1.1765137f,   -0.17297363f,  -0.08996582f,   0.058837891f },
    { 0.47045898f,  -0.5559082f,    0.3470459f,   -0.41467285f  },
    { 0.81774902f,  -0.6907959f,    0.27453613f,  -0.13110352f  },
    { 1.3527832f,   -0.47705078f,   0.088867188f,  0.009765625f },
    {-0.12524414f,  -1.1975098f,   -0.098266602f, -0.42260742f  },
    { 1.269043f,    -0.45727539f,   0.16687012f,  -0.01171875f  },
    { 1.2557373f,    0.12060547f,  -0.23376465f,  -0.17541504f  },
    { 0.9708252f,    0.47338867f,  -0.093261719f, -0.39831543f  },
    { 1.5489502f,   -0.4119873f,   -0.40942383f,   0.25378418f  },
    { 0.81066895f,   0.38647461f,   0.028198242f, -0.25500488f  },
    {-0.28662109f,  -0.89770508f,  -0.23730469f,  -0.50317383f  },
    { 1.1340332f,   -0.49304199f,   0.23010254f,  -0.030029297f },
    { 0.56555176f,  -0.78161621f,   0.21337891f,  -0.19763184f  },
    { 1.3729248f,   -0.50354004f,   0.097900391f,  0.0074462891f},
    { 1.1971436f,   -0.27880859f,   0.026733398f,  0.027099609f },
    { 1.1884766f,   -0.1875f,      -0.086181641f,  0.057739258f },
    { 1.0302734f,   -0.41943359f,   0.19067383f,  -0.021484375f },
    { 1.1361084f,   -0.12463379f,  -0.10192871f,   0.062133789f },
    { 0.20727539f,  -1.1016846f,    0.083984375f, -0.37072754f  },
    { 1.2468262f,   -0.34069824f,   0.044921875f,  0.021850586f },
    { 1.0241699f,    0.39648438f,  -0.092529297f, -0.36486816f  },
    { 0.87902832f,   0.40478516f,   0.0056152344f,-0.3190918f   },
    {-0.010742188f, -0.95324707f,  -0.065673828f, -0.5579834f   },
    { 0.75598145f,  -0.63342285f,   0.33691406f,  -0.15197754f  },
    { 1.5045166f,   -0.1574707f,   -0.40087891f,   0.030883789f },
    { 1.5947266f,   -0.49743652f,  -0.34472656f,   0.22912598f  },
    { 0.65100098f,   0.36608887f,   0.094604492f, -0.13818359f  },
};

constexpr float kHevagScale[16] = {
    0.0078125f,              0.00390625f,             0.001953125f,            0.0009765625f,
    0.00048828125f,          0.000244140625f,         0.0001220703125f,        0.00006103515625f,
    0.000030517578125f,      0.0000152587890625f,     0.00000762939453125f,    0.000003814697265625f,
    0.0000019073486328125f,  0.00000095367431640625f, 0.000000476837158203125f, 0.0000002384185791015625f,
};

bool IsSupportedWaveformType(u32 type) {
    switch (static_cast<WaveformType>(type)) {
    case WaveformType::PcmI16LittleEndian:
    case WaveformType::PcmI16BigEndian:
    case WaveformType::PcmI24LittleEndian:
    case WaveformType::PcmI24BigEndian:
    case WaveformType::PcmI32LittleEndian:
    case WaveformType::PcmI32BigEndian:
    case WaveformType::PcmF32LittleEndian:
    case WaveformType::PcmF32BigEndian:
    case WaveformType::Vag:
    case WaveformType::HeVag:
        return true;
    default:
        return false;
    }
}

bool IsVagWaveform(WaveformType type) {
    return type == WaveformType::Vag || type == WaveformType::HeVag;
}

void DecodeHevagUnit(const u8 unit[16], float (&hist)[4], float out28[28], u8& outFlag) {
    const u32 shift = unit[0] & 0x0Fu;
    u32 index = ((unit[0] >> 4) & 0x0Fu) | (unit[1] & 0xF0u);
    if (index > 127) {
        index = 0;
    }
    const u8 flag = unit[1] & 0x0Fu;
    outFlag = flag;

    const float scale = kHevagScale[shift];
    const float c0 = kHevagCoefs[index][0];
    const float c1 = kHevagCoefs[index][1];
    const float c2 = kHevagCoefs[index][2];
    const float c3 = kHevagCoefs[index][3];
    float h1 = hist[0];
    float h2 = hist[1];
    float h3 = hist[2];
    float h4 = hist[3];

    for (u32 i = 0; i < 28; ++i) {
        float sample = 0.0f;
        if (flag < 0x07u) {
            const u8 byte = unit[2 + (i >> 1)];
            const s32 raw = (i & 1u) ? static_cast<s32>(byte >> 4) : static_cast<s32>(byte & 0x0Fu);
            const s32 signed4 = (raw & 8) ? (raw - 16) : raw;
            const float code = static_cast<float>(signed4 * 16) * scale;
            sample = code + h1 * c0 + h2 * c1 + h3 * c2 + h4 * c3;
            sample = std::clamp(sample, -1.0f, 32767.0f / 32768.0f);
        }
        out28[i] = sample;
        h4 = h3;
        h3 = h2;
        h2 = h1;
        h1 = sample;
    }

    hist[0] = h1;
    hist[1] = h2;
    hist[2] = h3;
    hist[3] = h4;
}

} // namespace

u32 WaveformSampleBytes(WaveformType type) {
    switch (type) {
    case WaveformType::PcmI16LittleEndian:
    case WaveformType::PcmI16BigEndian:
    case WaveformType::Vag:
    case WaveformType::HeVag:
        return 2;
    case WaveformType::PcmI24LittleEndian:
    case WaveformType::PcmI24BigEndian:
        return 3;
    default:
        return 4;
    }
}

float ReadWaveformSample(const u8* sample, WaveformType type) {
    switch (type) {
    case WaveformType::PcmI16LittleEndian: {
        s16 value;
        std::memcpy(&value, sample, sizeof(value));
        return static_cast<float>(value) / 32768.0f;
    }
    case WaveformType::PcmI16BigEndian: {
        u16 value;
        std::memcpy(&value, sample, sizeof(value));
        return static_cast<float>(static_cast<s16>(std::byteswap(value))) / 32768.0f;
    }
    case WaveformType::PcmI24LittleEndian: {
        const s32 value = sample[0] | (sample[1] << 8) | (sample[2] << 16);
        return static_cast<float>((value ^ 0x800000) - 0x800000) / 8388608.0f;
    }
    case WaveformType::PcmI24BigEndian: {
        const s32 value = sample[2] | (sample[1] << 8) | (sample[0] << 16);
        return static_cast<float>((value ^ 0x800000) - 0x800000) / 8388608.0f;
    }
    case WaveformType::PcmI32LittleEndian: {
        s32 value;
        std::memcpy(&value, sample, sizeof(value));
        return static_cast<float>(static_cast<double>(value) / 2147483648.0);
    }
    case WaveformType::PcmI32BigEndian: {
        u32 value;
        std::memcpy(&value, sample, sizeof(value));
        return static_cast<float>(static_cast<double>(static_cast<s32>(std::byteswap(value))) /
                                  2147483648.0);
    }
    case WaveformType::PcmF32LittleEndian: {
        float value;
        std::memcpy(&value, sample, sizeof(value));
        return value;
    }
    case WaveformType::PcmF32BigEndian: {
        u32 bits;
        std::memcpy(&bits, sample, sizeof(bits));
        return std::bit_cast<float>(std::byteswap(bits));
    }
    default:
        return 0.0f;
    }
}

s32 SamplerVoice::Setup(const OrbisNgs2WaveformFormat& waveformFormat, u32 /*setupFlags*/) {
    if (!IsSupportedWaveformType(waveformFormat.waveformType)) {
        return ORBIS_NGS2_ERROR_INVALID_WAVEFORM_TYPE;
    }
    if (waveformFormat.numChannels < 1 || waveformFormat.numChannels > MaxVoiceChannels) {
        return ORBIS_NGS2_ERROR_INVALID_NUM_CHANNELS;
    }
    if (waveformFormat.sampleRate == 0) {
        return ORBIS_NGS2_ERROR_INVALID_SAMPLE_RATE;
    }

    Reset();
    format = waveformFormat;
    sampleBytes = WaveformSampleBytes(static_cast<WaveformType>(format.waveformType));
    frameBytes = sampleBytes * format.numChannels;
    setup = true;
    return ORBIS_OK;
}

s32 SamplerVoice::AddBlocks(const void* data, u32 blockFlags, u32 numBlocks,
                            const OrbisNgs2WaveformBlock* aBlock) {
    if (!setup) {
        return ORBIS_NGS2_ERROR_UNINIT_VOICE;
    }
    if (numBlocks < 1 || numBlocks > MaxWaveformBlocks) {
        return ORBIS_NGS2_ERROR_INVALID_NUM_WAVEFORM_BLOCKS;
    }
    if (!aBlock || !data) {
        return ORBIS_NGS2_ERROR_INVALID_WAVEFORM_BLOCK_ADDRESS;
    }

    if ((blockFlags & 0x1u) != 0) {
        blocks.clear();
        std::memset(vagHist, 0, sizeof(vagHist));
    }

    waveformData = data;
    const auto wfType = static_cast<WaveformType>(format.waveformType);
    const bool isVag = IsVagWaveform(wfType);
    for (const auto& block : std::span{aBlock, numBlocks}) {
        const u8* src = static_cast<const u8*>(data) + block.dataOffset;
        if (isVag) {
            const u32 ch = format.numChannels;
            const u32 interleaveUnits =
                (format.configData > 0 && format.configData <= 64) ? format.configData : 1u;
            const u32 groupBytes = ch * interleaveUnits * 16u;
            const u32 maxGroups = groupBytes ? (block.dataSize / groupBytes) : 0;

            u32 estFrames = maxGroups * interleaveUnits * 28u;
            if (block.numSamples > 0 && block.numSamples != InfiniteRepeats) {
                estFrames = std::min(estFrames, block.numSamples);
            }
            std::vector<float> pcm;
            pcm.reserve(static_cast<size_t>(estFrames) * ch);

            float ch28[MaxVoiceChannels][28];
            u32 decodedFrames = 0;
            u32 loopStartFrame = 0;
            bool sawLoopStart = false;
            bool vagLoopRepeat = false;
            bool streamEnded = false;

            for (u32 g = 0; g < maxGroups && !streamEnded; ++g) {
                const u8* grp = src + static_cast<size_t>(g) * groupBytes;
                for (u32 u = 0; u < interleaveUnits; ++u) {
                    const u8 firstFlag = grp[u * 16u + 1u] & 0x0Fu;
                    if (firstFlag >= 0x07u) {
                        streamEnded = true;
                        break;
                    }
                    for (u32 c = 0; c < ch; ++c) {
                        const u8* unitPtr =
                            grp + (static_cast<size_t>(c) * interleaveUnits + u) * 16u;
                        u8 chFlag = 0;
                        DecodeHevagUnit(unitPtr, vagHist[c], ch28[c], chFlag);
                        if (c == 0 && (chFlag == 0x06u || chFlag == 0x04u) && !sawLoopStart) {
                            loopStartFrame = decodedFrames;
                            sawLoopStart = true;
                        }
                        if (chFlag == 0x01u || chFlag == 0x05u) {
                            streamEnded = true;
                        } else if (chFlag == 0x03u) {
                            streamEnded = true;
                            vagLoopRepeat = true;
                        }
                    }
                    const size_t baseIdx = pcm.size();
                    pcm.resize(baseIdx + 28u * ch);
                    for (u32 k = 0; k < 28u; ++k) {
                        for (u32 c = 0; c < ch; ++c) {
                            pcm[baseIdx + static_cast<size_t>(k) * ch + c] = ch28[c][k];
                        }
                    }
                    decodedFrames += 28u;
                    if (streamEnded) {
                        break;
                    }
                }
            }

            const u32 numFrames = (block.numSamples == 0 || block.numSamples == InfiniteRepeats)
                                      ? decodedFrames
                                      : std::min(block.numSamples, decodedFrames);
            const u32 skipFrames = std::min(block.numSkipSamples, numFrames);
            SamplerBlock sb{};
            sb.data = src;
            sb.dataSize = block.dataSize;
            sb.decodedPcm = std::move(pcm);
            sb.numFrames = numFrames;
            sb.numRepeats = block.numRepeats;
            sb.loopStartFrame = loopStartFrame < numFrames ? loopStartFrame : 0u;
            sb.hasVagLoop = vagLoopRepeat;
            sb.position = static_cast<double>(skipFrames);
            sb.countedFrames = skipFrames;
            blocks.push_back(std::move(sb));
        } else {
            const u32 availableFrames = block.dataSize / frameBytes;
            const u32 numFrames = block.numSamples == 0 || block.numSamples == InfiniteRepeats
                                      ? availableFrames
                                      : std::min(block.numSamples, availableFrames);
            const u32 skipFrames = std::min(block.numSkipSamples, numFrames);
            SamplerBlock sb{};
            sb.data = src;
            sb.dataSize = block.dataSize;
            sb.numFrames = numFrames;
            sb.numRepeats = block.numRepeats;
            sb.position = static_cast<double>(skipFrames);
            sb.countedFrames = skipFrames;
            blocks.push_back(std::move(sb));
        }
    }
    return ORBIS_OK;
}

void SamplerVoice::ExitLoop() {
    for (auto& b : blocks) {
        b.hasVagLoop = false;
        if (b.numRepeats == InfiniteRepeats) {
            b.numRepeats = 0;
        }
    }
}

void SamplerVoice::Reset() {
    setup = false;
    playing = false;
    paused = false;
    format = {};
    sampleBytes = 0;
    frameBytes = 0;
    pitch = 1.0f;
    std::memset(vagHist, 0, sizeof(vagHist));
    numDecodedSamples = 0;
    waveformData = nullptr;
    blocks.clear();
}

void SamplerVoice::Stop() {
    playing = false;
    paused = false;
    std::memset(vagHist, 0, sizeof(vagHist));
    blocks.clear();
}

void SamplerVoice::Render(std::span<float> out, u32 numFrames, u32 systemSampleRate) {
    std::ranges::fill(out, 0.0f);
    if (!setup || !playing || paused || systemSampleRate == 0) {
        return;
    }

    const u32 channels = format.numChannels;
    const auto rawType = static_cast<WaveformType>(format.waveformType);
    const double step =
        (static_cast<double>(format.sampleRate) * static_cast<double>(pitch)) / systemSampleRate;

    auto retireFinishedBlocks = [&]() {
        while (!blocks.empty() && blocks.front().position >= blocks.front().numFrames) {
            auto& finished = blocks.front();
            const double carry = finished.position - finished.numFrames;
            if (finished.numFrames > 0 &&
                (finished.hasVagLoop || finished.numRepeats == InfiniteRepeats ||
                 finished.numRepeats > 0)) {
                if (!finished.hasVagLoop && finished.numRepeats != InfiniteRepeats) {
                    --finished.numRepeats;
                }
                const u32 start =
                    finished.loopStartFrame < finished.numFrames ? finished.loopStartFrame : 0u;
                const u32 loopLen = finished.numFrames - start;
                finished.position =
                    start + (loopLen > 0 ? std::fmod(carry, static_cast<double>(loopLen)) : 0.0);
                finished.countedFrames = start;
            } else {
                // Non-looping block exhausted: remember it so SystemRender can
                // report a waveform-block-complete callback (the game uses this
                // to feed the next PCM block of the streaming BGM).
                finishedBlocks.push_back(
                    FinishedBlock{finished.data, finished.dataSize});
                blocks.pop_front();
                if (!blocks.empty()) {
                    blocks.front().position += carry;
                }
            }
        }
    };

    for (u32 frame = 0; frame < numFrames; ++frame) {
        retireFinishedBlocks();
        if (blocks.empty()) {
            break;
        }

        auto& block = blocks.front();
        const u32 index = static_cast<u32>(block.position);
        const float fraction = static_cast<float>(block.position - index);
        const bool hasNext = index + 1 < block.numFrames;
        const SamplerBlock* nextBlock =
            (!hasNext && blocks.size() > 1 && blocks[1].numFrames > 0) ? &blocks[1] : nullptr;

        if (!block.decodedPcm.empty()) {
            const float* cur = block.decodedPcm.data() + static_cast<size_t>(index) * channels;
            const float* nxt = hasNext
                                   ? (cur + channels)
                                   : (nextBlock && !nextBlock->decodedPcm.empty()
                                          ? nextBlock->decodedPcm.data()
                                          : cur);
            for (u32 channel = 0; channel < channels; ++channel) {
                const float first = cur[channel];
                const float second = nxt[channel];
                out[static_cast<size_t>(frame) * channels + channel] =
                    first + (second - first) * fraction;
            }
        } else {
            if (!block.data) {
                blocks.pop_front();
                continue;
            }
            const u8* current = block.data + static_cast<size_t>(index) * frameBytes;
            const u8* nextPtr = hasNext
                                    ? (current + frameBytes)
                                    : (nextBlock && nextBlock->data ? nextBlock->data : nullptr);
            for (u32 channel = 0; channel < channels; ++channel) {
                const float first = ReadWaveformSample(current + channel * sampleBytes, rawType);
                const float second =
                    nextPtr ? ReadWaveformSample(nextPtr + channel * sampleBytes, rawType) : first;
                out[static_cast<size_t>(frame) * channels + channel] =
                    first + (second - first) * fraction;
            }
        }

        block.position += step;
        const u32 reached = std::min(static_cast<u32>(block.position), block.numFrames);
        numDecodedSamples += reached - block.countedFrames;
        block.countedFrames = reached;
    }
    // Retire blocks that completed on the final sample of this grain immediately so
    // SystemRender fires the waveform-block callback at the end of THIS grain instead of
    // waiting until the next grain (which otherwise dropped 256 frames of silence every 512 frames!).
    retireFinishedBlocks();
}

} // namespace Libraries::Ngs2
