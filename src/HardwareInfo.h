#pragma once
#include "Types.h"
#include "Localization.h"
#include <string>
#include <vector>
#include <cstdint>
#include <mutex>
#include <thread>
#include <atomic>
#include <condition_variable>

namespace Explorer2 {

struct HwDimmSlot {
    std::wstring slotLocator;
    std::wstring bankLocator;
    std::wstring memoryType;   // DDR4, DDR5, LPDDR5, etc.
    std::wstring formFactor;   // DIMM, SODIMM
    std::wstring manufacturer;
    std::wstring partNumber;
    std::wstring serialNumber;
    uint64_t sizeBytes = 0;
    uint32_t speedMHz = 0;
    uint32_t configuredSpeedMHz = 0;
    uint16_t dataWidthBits = 0;
};

struct HwCpuInfo {
    std::wstring brand;
    std::wstring vendor;
    std::wstring architecture;
    std::wstring socketDesignation;
    std::wstring microcodeRev;
    int family = 0;
    int model = 0;
    int stepping = 0;
    uint32_t baseFreqMHz = 0;
    uint32_t maxFreqMHz = 0;
    uint32_t physicalCores = 0;
    uint32_t logicalThreads = 0;
    uint32_t packages = 1;
    uint32_t numaNodes = 1;

    // Cache topology
    uint32_t l1DataKB = 0;
    uint32_t l1DataCount = 0;
    uint32_t l1InstKB = 0;
    uint32_t l1InstCount = 0;
    uint32_t l2KB = 0;
    uint32_t l2Count = 0;
    uint32_t l3KB = 0;
    uint32_t l3Count = 0;
    uint32_t cacheLineBytes = 64;

    // Instruction Set Extensions
    std::vector<std::wstring> isaFeatures;

    // Live Telemetry
    float totalLoadPct = 0.0f;
    float kernelLoadPct = 0.0f;
    std::vector<float> coreLoadPct;
    std::vector<float> loadHistory; // 60 samples (0..100%)

    // Built-in Pro Benchmark results
    double benchSingleCoreGops = 0.0;
    double benchMultiCoreGops = 0.0;
    double benchMpRatio = 0.0;
    double benchTimeMs = 0.0;
};

struct HwGpuInfo {
    std::wstring name;
    std::wstring vendorName;
    uint32_t vendorId = 0;
    uint32_t deviceId = 0;
    uint32_t subSysId = 0;
    uint32_t revision = 0;
    uint64_t dedicatedVramBytes = 0;
    uint64_t sharedSysMemBytes = 0;
    uint64_t dedicatedSystemBytes = 0;

    // Live GPU Telemetry (DXGI + optional NVML)
    uint64_t liveVramUsedBytes = 0;
    uint64_t liveSharedUsedBytes = 0;
    bool hasNvmlTelemetry = false;
    uint32_t gpuLoadPct = 0;
    uint32_t memControllerLoadPct = 0;
    uint32_t tempCelsius = 0;
    uint32_t fanSpeedPct = 0;
    uint32_t coreClockMHz = 0;
    uint32_t memClockMHz = 0;
    float powerDrawWatts = 0.0f;
    float powerLimitWatts = 0.0f;
    std::wstring driverVersion;
};

struct HwDisplayInfo {
    std::wstring deviceName;
    std::wstring monitorName;
    std::wstring gpuAdapterName;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t refreshHz = 0;
    uint32_t bitsPerPel = 32;
    bool isPrimary = false;
};

struct HwRamInfo {
    uint64_t totalBytes = 0;
    uint64_t usedBytes = 0;
    uint64_t availBytes = 0;
    float usedPct = 0.0f;

    uint64_t commitTotalBytes = 0;
    uint64_t commitLimitBytes = 0;
    uint64_t commitPeakBytes = 0;
    uint64_t kernelPagedBytes = 0;
    uint64_t kernelNonPagedBytes = 0;
    uint64_t systemCacheBytes = 0;

    std::vector<HwDimmSlot> dimms;
    std::vector<float> loadHistory; // 60 samples (0..100%)

    // Built-in RAM Bandwidth Benchmark
    double benchReadGBps = 0.0;
    double benchWriteGBps = 0.0;
    double benchCopyGBps = 0.0;
};

struct HwMotherboardInfo {
    std::wstring boardManufacturer;
    std::wstring boardProduct;
    std::wstring boardVersion;
    std::wstring boardSerial;
    std::wstring biosVendor;
    std::wstring biosVersion;
    std::wstring biosReleaseDate;
    std::wstring systemManufacturer;
    std::wstring systemProductName;
    std::wstring systemSku;
    std::wstring chassisType;
    bool isUefiBoot = true;
    bool isSecureBoot = false;
};

// One row of the SMART table. ATA drives fill the normalized columns (current/worst/threshold);
// NVMe health-log entries only provide the pre-formatted raw text.
struct HwSmartAttr {
    int id = 0;                 // ATA attribute ID (0 for NVMe log entries)
    std::wstring name;
    bool hasNormalized = false;
    int current = 0;
    int worst = 0;
    int threshold = 0;          // -1: not known (an ATA table read without administrator rights has no thresholds)
    uint64_t raw = 0;
    std::wstring rawText;
    bool prefail = false;
    int status = -1;            // -1 info, 0 OK, 1 warning, 2 failing
};

enum class HwSmartState : int {
    NotQueried = 0,
    Ok,                         // data read successfully
    NeedsAdmin,                 // access denied: ATA SMART needs an elevated process
    Unsupported                 // controller/bus does not expose SMART (USB bridge, RAID, virtual...)
};

// Why a disk shows no SMART data (the Linux reader says which of its sources was missing)
enum class HwSmartNote : int {
    None = 0,
    NoTool,             // neither udisks2 nor smartctl is installed
    DriveHasNone,       // udisks2 has no SMART interface for the drive (USB stick, USB bridge, virtual disk)
    NeedsRoot,          // only smartctl could read it, and it may not open the device as this user
    NvmeNeedsNewUdisks, // udisks2 older than 2.10 does not read NVMe health data
    SmartSwitchedOff    // the drive supports SMART but it is disabled on it
};

struct HwPhysicalDisk {
    int index = 0;
    std::wstring devNode;       // Linux: the device, such as "/dev/sda"; empty on Windows
    std::wstring model;
    std::wstring vendor;
    std::wstring serialNumber;
    std::wstring firmwareRev;
    std::wstring busType;   // NVMe, SATA, USB, RAID, SAS
    std::wstring mediaType; // SSD / NVMe, HDD, Removable
    uint64_t capacityBytes = 0;
    uint32_t bytesPerSector = 512;
    bool supportsTrim = false;
    bool supportsCommandQueueing = false;
    bool isNvme = false;
    bool isRotational = false;

    // Temperature (live, degrees Celsius; -1 = unknown)
    int tempC = -1;
    int tempPeakC = -1;         // highest value seen in this session
    int tempWarnC = -1;
    int tempCritC = -1;
    std::vector<float> tempHistory; // 60 samples

    // SMART / health
    HwSmartState smartState = HwSmartState::NotQueried;
    int healthLevel = -1;       // -1 unknown, 0 OK, 1 warning, 2 failing
    int lifeRemainingPct = -1;  // SSD wear (100 = new), -1 unknown
    int64_t powerOnHours = -1;
    int64_t powerCycles = -1;
    int64_t bytesWritten = -1;  // host writes (approx. for ATA)
    int64_t bytesRead = -1;
    std::vector<HwSmartAttr> smartAttrs;
    HwSmartNote smartNote = HwSmartNote::None;
    std::wstring smartSource;   // Linux: where the values came from ("UDisks2", "smartctl")
};

// Linux: SMART data that arrived as text from udisks2 or smartctl (LinuxStorage.h), put into a disk's fields.
// Built on every platform, so that the self-tests can check it on the machine the program is written on.
namespace LinuxStorage {
struct UdisksDriveSmart;
struct UdisksAtaAttr;
struct NvmeHealth;
struct SmartctlReport;
}
namespace LinuxSmart {
void ApplyUdisksAta(HwPhysicalDisk& pd, const LinuxStorage::UdisksDriveSmart& drive, const std::vector<LinuxStorage::UdisksAtaAttr>& attrs);
void ApplyNvmeHealth(HwPhysicalDisk& pd, const LinuxStorage::NvmeHealth& health);
void ApplySmartctl(HwPhysicalDisk& pd, const LinuxStorage::SmartctlReport& report);
}

// Windows: the SMART attribute table of an ATA drive (SMART READ DATA, 512 bytes) put into a disk's fields. thr512 is
// the threshold table (SMART READ THRESHOLDS), or null when there is none - a table read without administrator rights
// has none, and the thresholds then show as not known (-1). verdict is the drive's own assessment (SMART RETURN
// STATUS): -1 not read, 0 passed, 1 failing; when read it is the first row. Built on every platform, so that the
// self-tests can check it.
namespace AtaSmart {
bool LooksLikeAttributeTable(const uint8_t* attr512);     // has power-on hours (9) or power cycles (12) among its entries
void ApplyTable(HwPhysicalDisk& pd, const uint8_t* attr512, const uint8_t* thr512, int verdict);
}

struct HwThermalSensor {
    std::wstring name;
    float tempC = 0.0f;
    float warnC = 0.0f;
    float critC = 0.0f;
};

struct HwLogicalVolume {
    std::wstring rootPath;
    std::wstring label;
    std::wstring fileSystem;
    std::wstring driveTypeStr;
    uint64_t totalBytes = 0;
    uint64_t freeBytes = 0;
    uint64_t usedBytes = 0;
    float usedPct = 0.0f;
    uint32_t serialNumber = 0;
    bool isCompressed = false;
    bool isEncrypted = false;
    bool isReady = true;
};

struct HwNetAdapter {
    std::wstring friendlyName;
    std::wstring description;
    std::wstring macAddress;
    std::wstring ipv4;
    std::wstring ipv6;
    std::wstring gateway;
    std::wstring dnsServers;
    uint64_t txLinkSpeedBps = 0;
    uint64_t rxLinkSpeedBps = 0;
    uint64_t totalRxBytes = 0;
    uint64_t totalTxBytes = 0;
    double liveRxBytesPerSec = 0.0;
    double liveTxBytesPerSec = 0.0;
    bool isConnected = false;
    bool isWireless = false;
};

struct HwProcessEntry {
    uint32_t pid = 0;
    std::wstring name;
    uint64_t workingSetBytes = 0;
    uint64_t privateBytes = 0;
    uint32_t threads = 0;
};

struct HwSystemInfo {
    std::wstring osName;
    std::wstring osBuildStr;
    std::wstring computerName;
    std::wstring userName;
    std::wstring systemDir;
    std::wstring powerStatusStr;
    std::wstring uptimeStr;
    uint64_t uptimeSeconds = 0;
    uint32_t processCount = 0;
    uint32_t threadCount = 0;
    uint32_t handleCount = 0;
    std::vector<std::wstring> audioOutputs;
    std::vector<std::wstring> audioInputs;
    std::vector<HwProcessEntry> topProcesses;
};

struct HwComPortInfo {
    std::wstring portName;          // e.g. L"COM3"
    int portNumber = 0;             // e.g. 3
    std::wstring friendlyName;      // e.g. L"USB-SERIAL CH340 (COM3)"
    std::wstring description;       // e.g. L"USB-SERIAL CH340"
    std::wstring busReportedDesc;   // e.g. L"USB2.0-Serial"
    std::wstring manufacturer;      // e.g. L"wch.cn"
    std::wstring vendorName;        // e.g. L"QinHeng Electronics (WCH)"
    std::wstring chipModel;         // e.g. L"QinHeng CH340 USB-UART"
    std::wstring vidPid;            // e.g. L"1A86:7523"
    std::wstring serialNumber;      // USB serial or instance suffix
    std::wstring serviceName;       // e.g. L"CH341SER_A64" / L"usbser" / L"FTDIBUS" / L"Serial"
    std::wstring driverVersion;     // e.g. L"3.8.2023.2"
    std::wstring driverProvider;    // e.g. L"wch.cn" / L"FTDI" / L"Microsoft"
    std::wstring locationInfo;      // e.g. L"Port_#0002.Hub_#0001"
    std::wstring pdoName;           // e.g. L"\\Device\\USBPDO-7"
    std::wstring ntDevicePath;      // e.g. L"\\Device\\Serial0" or L"\\Device\\USBSER000"
    std::wstring deviceInstanceId;  // e.g. L"USB\\VID_1A86&PID_7523\\..."
    std::wstring parentInstanceId;  // Parent USB device instance ID if composite/FTDI
    std::wstring hardwareIds;       // e.g. L"USB\\VID_1A86&PID_7523&REV_0264"
    uint32_t defaultBaud = 9600;
    uint8_t dataBits = 8;
    uint8_t stopBits = 0;           // 0=1, 1=1.5, 2=2
    uint8_t parity = 0;             // 0=None, 1=Odd, 2=Even, 3=Mark, 4=Space
    uint32_t problemCode = 0;
    std::wstring statusStr;         // e.g. L"OK"
    bool isUsbBacked = false;
    bool isBluetooth = false;
    bool isVirtual = false;
};

struct HwUsbNodeInfo {
    int nodeIndex = 0;
    int parentIndex = -1;
    int depth = 0;                  // 0=Host Controller, 1=Root Hub, 2=Hub/Port Device, 3+=Child Device/Interface
    int portNumber = 0;             // Parsed from "Port_#0004" if > 0
    int hubNumber = 0;              // Parsed from "Hub_#0001" if > 0
    int childCount = 0;
    bool isLastSibling = false;
    uint32_t ancestorContinueMask = 0; // Bit d is 1 if ancestor at depth d has more siblings below
    bool isController = false;
    bool isRootHub = false;
    bool isHub = false;
    bool isComposite = false;
    bool isInterface = false;
    std::wstring displayName;       // Best human-readable name (BusReported + Friendly/Desc)
    std::wstring friendlyName;
    std::wstring description;
    std::wstring busReportedDesc;   // Direct USB firmware iProduct string (DEVPKEY_Device_BusReportedDeviceDesc)
    std::wstring categoryBadge;     // L"xHCI", L"EHCI", L"ROOT", L"HUB", L"COM3", L"HID", L"AUDIO", L"DISK", L"BT", L"CAM", L"NET", L"COMP", L"USB"
    uint32_t badgeColor = 0x0284C7;
    std::wstring className;         // e.g. L"USB", L"Ports", L"HIDClass", L"Media", L"Bluetooth"
    std::wstring vidPid;            // e.g. L"046D:C52B"
    std::wstring revStr;            // e.g. L"24.11" (from REV_xxxx)
    std::wstring vendorName;        // Resolved vendor name from VID or Mfg
    std::wstring manufacturer;      // OS INF Manufacturer
    std::wstring chipModel;         // Identified bridge/controller chip if known
    std::wstring serviceDriver;     // e.g. L"USBXHCI", L"USBHUB3", L"usbccgp", L"HidUsb"
    std::wstring driverVersion;     // e.g. L"10.0.19041.4355"
    std::wstring driverProvider;
    std::wstring driverKey;
    std::wstring locationInfo;      // e.g. L"Port_#0004.Hub_#0001"
    std::wstring pdoName;           // e.g. L"\\Device\\USBPDO-5"
    std::wstring deviceInstanceId;  // e.g. L"USB\\VID_046D&PID_C52B\\..."
    std::wstring parentInstanceId;
    std::wstring hardwareIds;
    std::wstring serialNumber;
    std::wstring comPortName;       // e.g. L"COM3" if this node or its child interface exposes a COM port
    std::wstring speedHint;         // e.g. L"USB 3.x (xHCI)", L"USB 2.0"
    std::wstring statusStr;         // e.g. L"OK (DN_STARTED)"
    uint32_t problemCode = 0;
    uint32_t devNodeStatus = 0;
};

class HardwareInspector {
public:
    HardwareInspector();
    ~HardwareInspector();

    // When syncForCli is false (default for UI), runs only < 0.5 ms in-memory/registry/CPUID queries
    // on the calling thread and offloads NVML, DXGI, Disk SMART, Network, Audio, Processes & PDH to a background thread.
    void InitializeStaticInventory(bool syncForCli = false);
    void EnsureDiskModelsLoaded();
    void RefreshFullInventory(bool syncForCli = false);
    void UpdateLiveTelemetry(bool syncForCli = false);

    // Non-blocking background refresh requests for UI commands
    void RequestAsyncRefresh(bool fullInventory, bool allSmart, int singleSmartDisk = -1);
    void RequestUsbComRefresh(bool syncForCli = false);
    bool ApplyStagedData();
    bool IsAsyncBusy() const { return m_workerBusy.load(std::memory_order_relaxed); }
    bool HasStagedData() const { return m_hasStagedData.load(std::memory_order_relaxed); }
    void WaitForAsync();

    void RunCpuBenchmark();
    void RunRamBenchmark();

    std::wstring BuildFullTextReport(Lang lang) const;
    // Raw diagnostic dump (SMART tables, thermal zones, CPU deltas) used by `Explorer2.exe --dump-hw <file>`.
    std::wstring BuildDiagnosticsDump() const;

    const HwCpuInfo& GetCpu() const { return m_cpu; }
    const std::vector<HwGpuInfo>& GetGpus() const { return m_gpus; }
    const std::vector<HwDisplayInfo>& GetDisplays() const { return m_displays; }
    const HwRamInfo& GetRam() const { return m_ram; }
    const HwMotherboardInfo& GetMotherboard() const { return m_mobo; }
    const std::vector<HwPhysicalDisk>& GetPhysicalDisks() const { return m_physDisks; }
    const std::vector<HwLogicalVolume>& GetVolumes() const { return m_volumes; }
    const std::vector<HwNetAdapter>& GetNetworks() const { return m_networks; }
    const HwSystemInfo& GetSystem() const { return m_system; }
    const std::vector<HwUsbNodeInfo>& GetUsbTree() const { return m_usbTree; }
    const std::vector<HwComPortInfo>& GetComPorts() const { return m_comPorts; }

    const std::vector<float>& GetGpuLoadHistory() const { return m_gpuLoadHistory; }
    const std::vector<float>& GetNetRxHistoryKBps() const { return m_netRxHistoryKBps; }

    // Temperatures
    const std::vector<HwThermalSensor>& GetAcpiThermalZones() const { return m_thermalZones; }
    const std::vector<float>& GetAcpiTempHistory() const { return m_acpiTempHistory; }
    const std::vector<float>& GetGpuTempHistory() const { return m_gpuTempHistory; }

    static bool IsProcessElevated();
    // Opens the classic Windows "Properties" dialog of a network connection (same as ncpa.cpl > right click > Properties).
    // Falls back to opening the Network Connections folder when the adapter cannot be matched.
    static void OpenNetworkAdapterProperties(HWND owner, const std::wstring& connectionName);

    bool IsInitialized() const { return m_initialized; }

private:
    void QueryCpuStatic();
    void QueryMotherboardAndSmbios();
    void QueryFastSystemAndRam(bool includeStaticOs);
    void QueryFastVolumes();
    void QueryGpusAndDisplays();
    void QueryPhysicalDisksAndVolumes();
    void QueryNetworkAdapters(bool updateThroughputOnly);
    void QuerySystemAndAudio(bool fullRefresh);
    void QueryUsbAndComPorts();

    void UpdateCpuLivePerCoreLoad();
    void UpdateGpuLiveTelemetry();
    void UpdateDiskTemperatures();
    void UpdateAcpiThermalZones();
    void RefreshDiskSmartOnVector(std::vector<HwPhysicalDisk>& disks, int physIndex);

    void StartWorkerThreadIfNeeded();
    void WorkerLoop();
    void PublishWorkerStateToStaged();

    bool m_initialized = false;
    HwCpuInfo m_cpu;
    std::vector<HwGpuInfo> m_gpus;
    std::vector<HwDisplayInfo> m_displays;
    HwRamInfo m_ram;
    HwMotherboardInfo m_mobo;
    std::vector<HwPhysicalDisk> m_physDisks;
    std::vector<HwLogicalVolume> m_volumes;
    std::vector<HwNetAdapter> m_networks;
    HwSystemInfo m_system;
    std::vector<HwUsbNodeInfo> m_usbTree;
    std::vector<HwComPortInfo> m_comPorts;

    std::vector<float> m_gpuLoadHistory;
    std::vector<float> m_netRxHistoryKBps;
    std::vector<float> m_netTxHistoryKBps;

    std::vector<HwThermalSensor> m_thermalZones;
    std::vector<float> m_acpiTempHistory;
    std::vector<float> m_gpuTempHistory;
    ULONGLONG m_lastDiskTempTick = 0;

    // PDH query for "\Thermal Zone Information(*)\Temperature" (opaque handles)
    void* m_pdhThermalQuery = nullptr;
    void* m_pdhThermalCounter = nullptr;
    bool m_pdhThermalTried = false;

    // Previous per-core idle/kernel/user timestamps for delta CPU %
    struct CoreTimeSample {
        int64_t idle = 0;
        int64_t kernel = 0;
        int64_t user = 0;
    };
    std::vector<CoreTimeSample> m_prevCoreTimes;

    // Previous network byte counters & timestamp for live RX/TX throughput
    ULONGLONG m_prevNetTick = 0;
    uint64_t m_prevTotalRx = 0;
    uint64_t m_prevTotalTx = 0;
    ULONGLONG m_lastProcessSnapTick = 0;

    // Optional dynamically loaded NVML library for NVIDIA GPU sensors
    HMODULE m_hNvml = nullptr;
    bool m_nvmlReady = false;
    bool m_nvmlTried = false;

    // Background worker & lock-free / micro-locked staging state for non-blocking UI
    struct StagedData {
        std::vector<HwGpuInfo> gpus;
        std::vector<HwDisplayInfo> displays;
        std::vector<HwPhysicalDisk> physDisks;
        std::vector<HwLogicalVolume> volumes;
        std::vector<HwNetAdapter> networks;
        std::vector<std::wstring> audioOutputs;
        std::vector<std::wstring> audioInputs;
        std::vector<HwProcessEntry> topProcesses;
        std::vector<HwThermalSensor> thermalZones;
        std::vector<HwUsbNodeInfo> usbTree;
        std::vector<HwComPortInfo> comPorts;
        std::vector<float> gpuLoadHistory;
        std::vector<float> netRxHistoryKBps;
        std::vector<float> netTxHistoryKBps;
        std::vector<float> acpiTempHistory;
        std::vector<float> gpuTempHistory;
    };

    // Worker-owned working copies (only accessed on m_workerThread)
    StagedData m_wState;
    // Mutex-protected staged snapshot (swapped to UI thread in ApplyStagedData)
    mutable std::mutex m_stageMutex;
    StagedData m_staged;
    std::atomic<bool> m_hasStagedData{ false };

    std::thread m_workerThread;
    bool m_workerStarted = false;
    mutable std::mutex m_workerMutex;
    std::condition_variable m_workerCv;
    std::condition_variable m_doneCv;
    std::atomic<bool> m_stopWorker{ false };
    std::atomic<bool> m_workerBusy{ false };
    std::atomic<bool> m_reqFullRefresh{ false };
    std::atomic<bool> m_reqAllSmart{ false };
    std::atomic<int>  m_reqSingleSmartDisk{ -1 };
    std::atomic<bool> m_reqLiveUpdate{ false };
    std::atomic<bool> m_reqUsbComRefresh{ false };
};

} // namespace Explorer2
