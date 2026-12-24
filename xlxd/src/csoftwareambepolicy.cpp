// SPDX-License-Identifier: GPL-3.0-or-later
#include "main.h"
#include "csoftwareambepolicy.h"
#ifdef XLXD_SOFTWARE_AMBE
#include <cstring>
#include <algorithm>

static_assert(NB_OF_MODULES >= 1 && NB_OF_MODULES <= 26, "Module range A-Z");
namespace {
constexpr uint32_t allModules=(uint32_t(1)<<NB_OF_MODULES)-1;
uint32_t bit(char m) { return m>='A' && m<'A'+NB_OF_MODULES ? uint32_t(1)<<(m-'A') : 0; }
}
CSoftwareAmbePolicy::CSoftwareAmbePolicy(): m_State{allModules,0,NB_OF_MODULES,0,0,0,0} {}
CSoftwareAmbePolicy &CSoftwareAmbePolicy::Instance() {
    // Process-lifetime controller outlives global reflector destruction.
    static auto *policy=new CSoftwareAmbePolicy;
    return *policy;
}
bool CSoftwareAmbePolicy::Configure(const char *modules,const char *limit) {
    uint32_t enabled=allModules;
    unsigned maximum=NB_OF_MODULES;
    if(modules && std::strcmp(modules,"ALL")) {
        enabled=0;
        if(std::strcmp(modules,"NONE")) {
            if(!*modules) return false;
            for(const char *p=modules;*p;++p) {
                uint32_t b=bit(*p);
                if(!b || (enabled&b)) return false;
                enabled|=b;
            }
        }
    }
    if(limit) {
        if(!*limit) return false;
        maximum=0;
        for(const char *p=limit;*p;++p) {
            if(*p<'0'||*p>'9') return false;
            maximum=maximum*10+unsigned(*p-'0');
            if(maximum>NB_OF_MODULES) return false;
        }
    }
    std::lock_guard<std::mutex> lock(m_Mutex);
    if(m_State.count) return false;
    m_State={enabled,0,maximum,0,0,0,0};
    return true;
}
bool CSoftwareAmbePolicy::Acquire(char module) {
    std::lock_guard<std::mutex> lock(m_Mutex);
    uint32_t b=bit(module);
    if(!b || !(m_State.enabled&b)) { ++m_State.disabled; return false; }
    if(m_State.count>=m_State.limit || (m_State.active&b)) { ++m_State.capped; return false; }
    m_State.active|=b;
    ++m_State.count;
    m_State.peak=std::max(m_State.peak,m_State.count);
    return true;
}
void CSoftwareAmbePolicy::Release(char module) {
    std::lock_guard<std::mutex> lock(m_Mutex);
    uint32_t b=bit(module);
    if(m_State.active&b) { m_State.active&=~b; --m_State.count; }
}
CSoftwareAmbePolicy::Snapshot CSoftwareAmbePolicy::Status() {
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_State;
}
#endif
