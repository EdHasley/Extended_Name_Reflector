// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef csoftwareambepolicy_h
#define csoftwareambepolicy_h
#ifdef XLXD_SOFTWARE_AMBE
#include <mutex>
#include <string>
#include <cstdint>

class CSoftwareAmbePolicy {
public:
    struct Snapshot {
        uint32_t enabled, active;
        unsigned limit, count, peak;
        uint64_t disabled, capped;
    };
    static CSoftwareAmbePolicy &Instance();
    // Startup configuration; reject invalid input atomically and never
    // reconfigure while leases are held. nullptr means default.
    bool Configure(const char *modules, const char *limit);
    bool Acquire(char module);
    void Release(char module);
    Snapshot Status();
private:
    CSoftwareAmbePolicy();
    std::mutex m_Mutex;
    Snapshot m_State;
};

// Lifetime of one stream; release even on allocation failure or destruction.
class CSoftwareAmbeLease {
public:
    CSoftwareAmbeLease() = default;
    ~CSoftwareAmbeLease() { Reset(); }
    CSoftwareAmbeLease(const CSoftwareAmbeLease&) = delete;
    CSoftwareAmbeLease& operator=(const CSoftwareAmbeLease&) = delete;
    bool Acquire(char module) {
        if (m_Module || !CSoftwareAmbePolicy::Instance().Acquire(module)) return false;
        m_Module=module; return true;
    }
    void Reset() {
        if (m_Module) { CSoftwareAmbePolicy::Instance().Release(m_Module); m_Module=0; }
    }
private:
    char m_Module=0;
};
#endif
#endif
