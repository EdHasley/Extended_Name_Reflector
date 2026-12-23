// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef XLXD_CSOFTWAREAMBE_H
#define XLXD_CSOFTWAREAMBE_H
#ifdef XLXD_SOFTWARE_AMBE
#include <cstddef>
#include <cstdint>
#include <mbelib-neo/mbelib.h>

// One non-shared codec context per reflector stream. Call under stream lock.
class CSoftwareAmbe {
public:
    enum Codec { DStar = 1, DMR = 2 };
    explicit CSoftwareAmbe(Codec input);
    ~CSoftwareAmbe();
    CSoftwareAmbe(const CSoftwareAmbe&) = delete;
    CSoftwareAmbe& operator=(const CSoftwareAmbe&) = delete;
    bool Ready() const;
    bool Convert(const uint8_t* input, std::size_t inputSize,
                 uint8_t* output, std::size_t outputSize);
    Codec Output() const { return m_Input == DStar ? DMR : DStar; }
    // DMR burst voice is a 72-bit MSB-first dibit stream, not linear bitplanes.
    static void UnpackDmr(const uint8_t bytes[9], char frame[4][24]);
    static void PackDmr(const char frame[4][24], uint8_t bytes[9]);
private:
    Codec m_Input;
    mbe_ambe2400_encoder* m_DStar;
    mbe_ambe2450_encoder* m_Dmr;
    mbe_parms m_Dec, m_DecPrev, m_DecEnhanced;
    mbe_parms m_Enc, m_EncPrev, m_EncEnhanced;
    bool m_Failed;
};
#endif
#endif
