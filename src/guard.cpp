#include "common.h"
#include <ws2tcpip.h>
#include <fwpmu.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <sstream>

// Stable object IDs allow removal without touching any other firewall policy.
static GUID provider = {0xd37e2571,0x6bc9,0x4918,{0x93,0x7c,0x5e,0x61,0xa2,0x72,0x91,0x81}};
static GUID sublayer = {0xd37e2572,0x6bc9,0x4918,{0x93,0x7c,0x5e,0x61,0xa2,0x72,0x91,0x81}};
static GUID Key(unsigned n) { auto k = provider; k.Data1 += 10 + n; return k; }
struct Engine {
    HANDLE h{};
    Engine() { Check(FwpmEngineOpen0(nullptr, RPC_C_AUTHN_WINNT, nullptr, nullptr, &h), "Open WFP (administrator required)"); }
    ~Engine() { if (h) FwpmEngineClose0(h); }
    operator HANDLE() const { return h; }
};
struct Transaction {
    HANDLE h; bool done{};
    Transaction(HANDLE e) : h(e) { Check(FwpmTransactionBegin0(h, 0), "Begin WFP transaction"); }
    ~Transaction() { if (!done) FwpmTransactionAbort0(h); }
    void Commit() { Check(FwpmTransactionCommit0(h), "Commit WFP transaction"); done = true; }
};
static void IgnoreExists(DWORD r, const char* what) { if (r != FWP_E_ALREADY_EXISTS) Check(r, what); }
static void DeleteFilter(HANDLE e, unsigned index) {
    auto k = Key(index); auto r = FwpmFilterDeleteByKey0(e, &k);
    if (r != FWP_E_FILTER_NOT_FOUND) Check(r, "Delete own WFP filter");
}
static void Objects(HANDLE e) {
    FWPM_PROVIDER0 p{}; p.providerKey = provider;
    p.displayData.name = const_cast<wchar_t*>(L"FolderProxy persistent network guard");
    p.flags = FWPM_PROVIDER_FLAG_PERSISTENT;
    p.serviceName = const_cast<wchar_t*>(ServiceName);
    IgnoreExists(FwpmProviderAdd0(e, &p, nullptr), "Add WFP provider");
    FWPM_SUBLAYER0 sl{}; sl.subLayerKey = sublayer; sl.providerKey = &provider;
    sl.displayData.name = const_cast<wchar_t*>(L"FolderProxy fail-closed guard");
    sl.flags = FWPM_SUBLAYER_FLAG_PERSISTENT; sl.weight = 0xF100;
    IgnoreExists(FwpmSubLayerAdd0(e, &sl, nullptr), "Add WFP sublayer");
}
static void AddBlock(HANDLE e, unsigned index, bool v6, bool boot, UINT64 tun) {
    auto key = Key(index);
    FWPM_FILTER0 f{}; f.filterKey = key; f.providerKey = &provider; f.subLayerKey = sublayer;
    f.displayData.name = const_cast<wchar_t*>(boot ? L"FolderProxy boot-time network block" : L"FolderProxy: physical egress restricted to core");
    f.layerKey = boot ? (v6 ? FWPM_LAYER_OUTBOUND_TRANSPORT_V6 : FWPM_LAYER_OUTBOUND_TRANSPORT_V4)
                      : (v6 ? FWPM_LAYER_ALE_AUTH_CONNECT_V6 : FWPM_LAYER_ALE_AUTH_CONNECT_V4);
    f.flags = boot ? FWPM_FILTER_FLAG_BOOTTIME : FWPM_FILTER_FLAG_PERSISTENT;
    f.action.type = FWP_ACTION_BLOCK;
    f.weight.type = FWP_UINT8; f.weight.uint8 = 10;
    FWPM_FILTER_CONDITION0 c[2]{};
    // Permit local IPC. Other applications cannot escape through local helpers:
    // their physical egress is subject to the same guard.
    c[0].fieldKey = FWPM_CONDITION_FLAGS;
    c[0].matchType = FWP_MATCH_FLAGS_NONE_SET;
    c[0].conditionValue.type = FWP_UINT32;
    c[0].conditionValue.uint32 = FWP_CONDITION_FLAG_IS_LOOPBACK;
    f.numFilterConditions = 1;
    if (!boot) {
        c[1].fieldKey = FWPM_CONDITION_IP_NEXTHOP_INTERFACE;
        c[1].matchType = FWP_MATCH_NOT_EQUAL;
        // The next-hop LUID is the interface selected by the route, including
        // an explicitly bound interface. Zero means no TUN is authorized.
        c[1].conditionValue.type = FWP_UINT64;
        c[1].conditionValue.uint64 = &tun;
        f.numFilterConditions = 2;
    }
    f.filterCondition = c;
    Check(FwpmFilterAdd0(e, &f, nullptr, nullptr), boot ? "Add boot-time filter" : "Add persistent egress filter");
}
static void AddCorePermit(HANDLE e, unsigned index, bool v6, FWP_BYTE_BLOB* app) {
    FWPM_FILTER0 f{}; f.filterKey = Key(index); f.providerKey = &provider; f.subLayerKey = sublayer;
    f.displayData.name = const_cast<wchar_t*>(L"FolderProxy: installed proxy core physical egress");
    f.flags = FWPM_FILTER_FLAG_PERSISTENT;
    f.layerKey = v6 ? FWPM_LAYER_ALE_AUTH_CONNECT_V6 : FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    f.action.type = FWP_ACTION_PERMIT; f.weight.type = FWP_UINT8; f.weight.uint8 = 15;
    FWPM_FILTER_CONDITION0 c{}; c.fieldKey = FWPM_CONDITION_ALE_APP_ID;
    c.matchType = FWP_MATCH_EQUAL; c.conditionValue.type = FWP_BYTE_BLOB_TYPE; c.conditionValue.byteBlob = app;
    f.filterCondition = &c; f.numFilterConditions = 1;
    Check(FwpmFilterAdd0(e, &f, nullptr, nullptr), "Add core egress exception");
}
static void AddDhcp(HANDLE e, unsigned index, bool v6) {
    wchar_t win[MAX_PATH]{}; GetWindowsDirectoryW(win, MAX_PATH);
    auto svc = fs::path(win) / L"System32" / L"svchost.exe";
    FWP_BYTE_BLOB* app{}; Check(FwpmGetAppIdFromFileName0(svc.c_str(), &app), "DHCP application ID");
    FWPM_FILTER0 f{}; f.filterKey = Key(index); f.providerKey = &provider; f.subLayerKey = sublayer;
    f.displayData.name = const_cast<wchar_t*>(L"FolderProxy: DHCP only, system service");
    f.flags = FWPM_FILTER_FLAG_PERSISTENT;
    f.layerKey = v6 ? FWPM_LAYER_ALE_AUTH_CONNECT_V6 : FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    f.action.type = FWP_ACTION_PERMIT; f.weight.type = FWP_UINT8; f.weight.uint8 = 15;
    FWPM_FILTER_CONDITION0 c[4]{};
    c[0].fieldKey = FWPM_CONDITION_ALE_APP_ID; c[0].matchType = FWP_MATCH_EQUAL;
    c[0].conditionValue.type = FWP_BYTE_BLOB_TYPE; c[0].conditionValue.byteBlob = app;
    c[1].fieldKey = FWPM_CONDITION_IP_PROTOCOL; c[1].matchType = FWP_MATCH_EQUAL;
    c[1].conditionValue.type = FWP_UINT8; c[1].conditionValue.uint8 = IPPROTO_UDP;
    c[2].fieldKey = FWPM_CONDITION_IP_LOCAL_PORT; c[2].matchType = FWP_MATCH_EQUAL;
    c[2].conditionValue.type = FWP_UINT16; c[2].conditionValue.uint16 = v6 ? 546 : 68;
    c[3].fieldKey = FWPM_CONDITION_IP_REMOTE_PORT; c[3].matchType = FWP_MATCH_EQUAL;
    c[3].conditionValue.type = FWP_UINT16; c[3].conditionValue.uint16 = v6 ? 547 : 67;
    f.filterCondition = c; f.numFilterConditions = 4;
    auto r = FwpmFilterAdd0(e, &f, nullptr, nullptr); FwpmFreeMemory0((void**)&app);
    Check(r, "Add DHCP exception");
}
void GuardInstall(const fs::path& core) {
    Engine e; Transaction t(e); Objects(e);
    FWP_BYTE_BLOB* app{};
    Check(FwpmGetAppIdFromFileName0(core.c_str(), &app), "Core application ID");
    try {
        for (unsigned i = 0; i < 8; ++i) DeleteFilter(e, i);
        AddBlock(e, 0, false, false, 0); AddBlock(e, 1, true, false, 0);
        AddBlock(e, 2, false, true, 0); AddBlock(e, 3, true, true, 0);
        AddDhcp(e, 4, false); AddDhcp(e, 5, true);
        AddCorePermit(e, 6, false, app); AddCorePermit(e, 7, true, app);
        t.Commit();
    } catch (...) { FwpmFreeMemory0((void**)&app); throw; }
    FwpmFreeMemory0((void**)&app);
}
void GuardSetTun(UINT64 luid) {
    Engine e; Transaction t(e);
    DeleteFilter(e, 0); DeleteFilter(e, 1);
    AddBlock(e, 0, false, false, luid); AddBlock(e, 1, true, false, luid);
    t.Commit();
}
bool GuardPresent() {
    Engine e;
    for (unsigned i : {0u,1u,4u,5u,6u,7u}) {
        FWPM_FILTER0* f{}; auto key = Key(i);
        auto r = FwpmFilterGetByKey0(e, &key, &f);
        if (r == FWP_E_FILTER_NOT_FOUND) return false;
        Check(r, "Query guard");
        bool enabled = (f->flags & FWPM_FILTER_FLAG_DISABLED) == 0;
        FwpmFreeMemory0((void**)&f);
        if (!enabled) return false;
    }
    return true;
}
std::string GuardReport() {
    Engine e; std::ostringstream out;
    out << "FolderProxy read-only diagnostics\nService: " << Utf8(ServiceState()) << "\nTUN LUID: " << TunLuid() << '\n';
    FWPM_PROVIDER0* p{}; DWORD result=FwpmProviderGetByKey0(e,&provider,&p);
    if(result==ERROR_SUCCESS) {
        out << "Provider service: " << (p->serviceName ? Utf8(p->serviceName) : "(none)") << '\n';
        FwpmFreeMemory0((void**)&p);
    } else out << "Provider query: " << result << '\n';
    for(unsigned i=0;i<8;++i) {
        auto key=Key(i);FWPM_FILTER0* f{};
        auto r=FwpmFilterGetByKey0(e,&key,&f);
        out << "Filter " << i << ": ";
        if(r==ERROR_SUCCESS) {
            out << "flags=" << f->flags << " action=" << f->action.type << " conditions=" << f->numFilterConditions;
            for(UINT32 j=0;j<f->numFilterConditions;++j) {
                auto& c=f->filterCondition[j];
                if(IsEqualGUID(c.fieldKey,FWPM_CONDITION_IP_NEXTHOP_INTERFACE))
                    out << " authorizedTunLuid=" << *c.conditionValue.uint64;
            }
            out << '\n'; FwpmFreeMemory0((void**)&f);
        } else out << "query-error=" << r << '\n';
    }
    out << "This report verifies registration only. It does not prove packet blocking or reboot protection.\n";
    return out.str();
}
void GuardRemove() {
    Engine e; Transaction t(e);
    for (unsigned i = 0; i < 8; ++i) DeleteFilter(e, i);
    auto r = FwpmSubLayerDeleteByKey0(e, &sublayer);
    if (r != FWP_E_SUBLAYER_NOT_FOUND) Check(r, "Remove WFP sublayer");
    r = FwpmProviderDeleteByKey0(e, &provider);
    if (r != FWP_E_PROVIDER_NOT_FOUND) Check(r, "Remove WFP provider");
    t.Commit();
}
UINT64 TunLuid() {
    NET_LUID luid{};
    if (ConvertInterfaceAliasToLuid(TunName, &luid) != NO_ERROR) return 0;
    MIB_IF_ROW2 row{}; row.InterfaceLuid = luid;
    if (GetIfEntry2(&row) != NO_ERROR || row.OperStatus != IfOperStatusUp) return 0;
    return luid.Value;
}
