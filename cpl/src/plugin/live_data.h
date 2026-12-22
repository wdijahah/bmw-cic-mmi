/* Live car data recorder (livedata.on): which values of the car's vehicle block (MOST FBlock 0x05) HmiMain has, their
 * function numbers, and a summary of what the car sends for them during a drive. No HmiMain calls in here.
 *
 * HmiMain B1107-501-1123S, CPxyVehicle's constructor 0x08cc5a28: each value below is a property object in the proxy:
 * +0 its vtable + 8, +20 the proxy once the function is added, +28 the function number (u16). In the car a row is used
 * only if the vtable at its offset is the one of its class. */
#ifndef CPL_LIVE_DATA_H
#define CPL_LIVE_DATA_H

/* One row per value: its offset in the proxy, its function number (HmiMain's CPxyVehicle setup, 0x08cc64f8, adds each one
 * with it: read there in the simulator, nav/vehfns.txt) and its class (vtable _ZTVN11CPxyVehicle<length><class>E).
 * asked: what a gauges page could use. HmiMain adds about half of them, by the car's coding; an asked one that is missing
 * is added by HmiMain's own call, as dark mode does for C31. */
struct LiveValue { unsigned short at, fn; unsigned char asked; const char* cls; };
static const LiveValue kLive[] = {
    {1736, 0x200, 0, "CChassisControl"},
    {1848, 0x201, 0, "CEDCKStatus"},
    {1976, 0x206, 0, "CRDCStatus"},
    {2104, 0x207, 1, "CRDCValues"},
    {2236, 0x20a, 0, "CRDCTireWarning"},
    {2364, 0x20b, 0, "CRDCTireFlat"},
    {2492, 0x20c, 0, "CRDCAcknowledge"},
    {2620, 0x210, 0, "CHandBrakeLight"},
    {2748, 0x21f, 0, "CTerminalStatus"},
    {2884, 0x220, 0, "CClampStatus"},
    {3036, 0x221, 1, "CCarSpeed"},
    {3164, 0x222, 0, "CDimmer"},
    {3292, 0x223, 0, "CLCDLuminance"},
    {3420, 0x224, 0, "CIgnitionKey"},
    {3564, 0x227, 0, "CDippedBeam"},
    {3700, 0x228, 1, "CGearBox"},
    {3828, 0x229, 0, "CDrivingCondition"},
    {3956, 0x22a, 0, "CCrash"},
    {4084, 0x22b, 1, "CEngineStatus"},
    {4212, 0x22c, 0, "CReverseGear"},
    {4340, 0x22d, 0, "CCurrentUnitsStatus"},
    {4500, 0x22e, 1, "COilDipstick"},
    {4636, 0x22f, 1, "COilDipstick2"},
    {4772, 0x230, 0, "CPDCStatus"},
    {4900, 0x231, 0, "CPDCDistance"},
    {5036, 0x232, 0, "CPDCAcousticMessage"},
    {5180, 0x240, 0, "CTypeVehicle"},
    {5308, 0x241, 0, "CTypeCountry"},
    {5436, 0x250, 0, "CRPAStatus"},
    {5576, 0x260, 0, "CHDCControl"},
    {5688, 0x261, 0, "CHDCStatus"},
    {5824, 0x409, 0, "CParkingBrake2"},
    {5952, 0x409, 0, "CParkingBrake2_PL4"},
    {6088, 0x410, 1, "CEnergyStatus"},
    {6216, 0x420, 0, "CErrorMemoryLock"},
    {6344, 0x500, 1, "CAccelerationVehicle"},
    {6476, 0x501, 0, "CAngularVelocity"},
    {6604, 0x502, 0, "CCheckSpeedInfo"},
    {6740, 0x505, 1, "CSteeringWheelAngle"},
    {6876, 0x507, 1, "CMileage"},
    {7016, 0x610, 0, "CRSE_Mid"},
    {7144, 0x620, 1, "CSteeringAngleDriver"},
    {7280, 0x621, 1, "CCarSpeed2"},
    {7408, 0x622, 1, "CLongitudinalAccelerationMassCenter"},
    {7536, 0x623, 1, "CLateralAccelerationMassCenter"},
    {7664, 0x624, 1, "CYawVelocityVehicle"},
    {7792, 0x625, 0, "CCheckSpeedInfo2"},
    {7928, 0x626, 0, "CDrivingCondition2"},
    {8056, 0x700, 0, "CClosedLoopSpeedControlCruiseControl"},
    {8200, 0x701, 0, "CVehiclePartType"},
    {8352, 0x702, 0, "COperationWiperSwitch"},
    {8480, 0x712, 1, "CWheelSpeed"},
    {8616, 0x720, 0, "CLightStatus"},
    {8764, 0x721, 0, "CPositionFoldingtopCabrioStatus"},
    {8892, 0x800, 0, "CControlParkConsumer"},
    {9020, 0x801, 0, "CRequestParkConsumer"},
    {9148, 0x900, 0, "CPowerFollowUpTime"},
    {9276, 0x910, 0, "CStatusVehicleFZM"},
    {9404, 0x920, 0, "CSecondsCounterSysFct"},
    {9532, 0xc00, 0, "CCurrentUnitsConfig"},
    {9644, 0xc01, 1, "CTyresStatus"},
    {9788, 0xc02, 1, "CTyrePressure"},
    {9920, 0xc03, 0, "CIDriveFASControl"},
    {10032, 0xc04, 0, "CIDriveFASStatus"},
    {10160, 0xc05, 0, "CConfigShiftLights"},
    {10288, 0xc06, 0, "CLCDLuminance2"},
    {10416, 0xc09, 1, "CTyreTemperature"},
    {10548, 0xc0a, 0, "CPowerConsumer"},
    {10676, 0xc0b, 0, "CPowerSupplyState"},
    {10804, 0xc0c, 0, "CStatusDriveVehicle"},
    {10932, 0xc0d, 0, "CSnowChainControl"},
    {11044, 0xc0e, 0, "CSnowChainStatus"},
    {11176, 0xc10, 0, "CConfigZV"},
    {11320, 0xc11, 0, "CCurrentUnitsConfigExt"},
    {11432, 0xc12, 0, "CCurrentUnitsStatusExt"},
    {11596, 0xc13, 0, "CIDriveFASControlExt"},
    {11708, 0xc14, 0, "CIDriveFASStatusExt"},
    {11880, 0xc15, 0, "CConfigHK"},
    {12008, 0xc1b, 0, "CFunctionConsumer"},
    {12120, 0xc1e, 0, "CNewCurrentUnitsConfigExt"},
    {12232, 0xc1f, 0, "CNewCurrentUnitsStatusExt"},
    {12404, 0xc20, 0, "CConfigDWA"},
    {12556, 0xc25, 0, "CConfigEDCK"},
    {12684, 0xc30, 0, "CConfigPowerButton"},
    {12812, 0xc31, 0, "CDayNight_ChangeOver"},
    {12940, 0xc35, 0, "CConfigLM"},
    {13092, 0xc36, 0, "CConfigLMExt"},
    {13236, 0xc37, 0, "CConfigTC"},
    {13364, 0xc38, 0, "CConfigLMExt2"},
    {13532, 0xc40, 0, "CConfigRainDeviceSensitivity"},
    {13660, 0xc50, 0, "CConfigSMFAMode"},
    {13788, 0xc60, 0, "CConfigALC"},
    {13916, 0xc65, 0, "CConfigTLC"},
    {14048, 0xc6f, 0, "CM_DriveTwoAudibleMessage"},
    {14176, 0xc70, 0, "CM_Drive"},
    {14348, 0xc71, 0, "CControlShiftlights"},
    {14480, 0xc72, 0, "CM_DriveTwo"},
    {14648, 0xc73, 0, "CVehicleDynamic"},
    {14788, 0xc74, 0, "CVehicleDynamicConfig"},
    {14928, 0xc75, 0, "CChassisNumber"},
    {15060, 0xc79, 0, "CVehicleDynamicConfigExt"},
    {15208, 0xc7a, 0, "CVehicleDynamicEngineScaling"},
    {15352, 0xc7b, 1, "CVehicleDynamicEngine"},
    {15480, 0xc76, 0, "CDisplayStatusDSC"},
    {15608, 0xc77, 1, "CWheelTorque"},
    {15740, 0xc80, 0, "CRemoteControlDoor"},
    {15852, 0xc81, 0, "CRemoteControlSignals"},
    {15964, 0xc82, 0, "CZVStatus"},
    {16092, 0xc83, 0, "CVehicleDoorSwitchState"},
    {16236, 0xc85, 0, "CIgnitionKeyControl"},
    {16348, 0xc8a, 0, "CRSE_TVKHIAvailability"},
    {16460, 0xc8a, 0, "CRSE_TVKHIAvailability_CIC_MID_PL4"},
    {16572, 0xc90, 0, "CTrailerStatus"},
    {16700, 0xc99, 0, "CEmergencyCallAutoTrigger"},
    {16828, 0xca0, 1, "CMileageKM"},
    {16956, 0xca1, 0, "CWheeltravel"},
    {17092, 0xca2, 0, "CWheeltravelRear"},
    {17224, 0xcad, 0, "COccupyingSeatPS"},
    {17352, 0xcae, 0, "CColorSwitch"},
    {17508, 0xcaf, 0, "CAlwaysOpen"},
    {17640, 0xcb1, 0, "CBeltLockSeatOccupancyPS"},
    {17772, 0xcb2, 1, "CValueSpeedIndicator"},
    {17900, 0xcb3, 0, "CDoorSensors"},
    {18032, 0xcb4, 0, "CBackDoor"},
    {18160, 0xcb5, 0, "CHandBrake"},
    {18288, 0xcb6, 0, "CBeltContacts"},
    {18428, 0xcb7, 1, "CBattery"},
    {18556, 0xcb8, 1, "CEngineTemperature"},
    {18684, 0xcb9, 1, "CAngleAcceleratorPedal"},
    {18812, 0xcba, 1, "CStatusMSAFunction"},
    {18940, 0xcbb, 0, "CWindowRegulatorPSD"},
    {19072, 0xcbc, 0, "CWindowRegulatorDRD"},
    {19204, 0xcbd, 0, "CSunroof"},
    {19336, 0xcbe, 1, "CEngineSpeed"},
    {19464, 0xcbf, 0, "CPushButtonMSA"},
    {19596, 0xcc1, 0, "CVehicleMode"},
    {19724, 0xcc2, 1, "CGearIndicator"},
    {19852, 0xcc3, 1, "CInjectionVolume"},
    {19980, 0xcc4, 0, "CTypeClassPerformance"},
    {20108, 0xcc5, 0, "CWindowRegulatorPSDR"},
    {20236, 0xcc7, 0, "CWindowRegulatorDRDR"},
    {20364, 0xcc8, 0, "CIntensityRain"},
    {20492, 0xcc9, 0, "CDSCLight"},
    {20620, 0xcca, 0, "CIndicate"},
    {20748, 0xccb, 1, "CActualValueTorque"},
    {20876, 0xccc, 1, "CActualValueMaxTorque"},
    {21004, 0xccd, 0, "CSwitchClutch"},
    {21132, 0xcce, 1, "CBrakePressure"},
    {21260, 0xccf, 0, "CContactBrakepedalDME"},
};
/* What came for one function: summed per minute in the log. Words are big-endian, as on the ring. */
enum { LIVE_FNS = 96, LIVE_BYTES = 8 };
struct LiveSum {
    unsigned short fn, len; unsigned n, told;
    unsigned char first[LIVE_BYTES], last[LIVE_BYTES];
    unsigned w0min, w0max, w1min, w1max;           /* first and second u16 */
    unsigned changes;                              /* how often the bytes differed from the message before */
};
static unsigned live_u16(const unsigned char* d, unsigned len, unsigned at) {
    return at + 2 <= len ? (unsigned)d[at] << 8 | d[at + 1] : 0;
}
/* One message of block 0x05 came in. Returns 0 if the table is full. */
static int live_take(LiveSum* t, unsigned* used, unsigned fn, const unsigned char* d, unsigned len) {
    unsigned i, k, n = len < LIVE_BYTES ? len : LIVE_BYTES;
    for (i = 0; i < *used && t[i].fn != fn; ++i) ;
    if (i == *used) {
        if (*used >= (unsigned)LIVE_FNS) return 0;
        LiveSum* s = &t[(*used)++];
        for (k = 0; k < sizeof *s; ++k) ((unsigned char*)s)[k] = 0;
        s->fn = (unsigned short)fn; s->len = (unsigned short)len;
        for (k = 0; k < n; ++k) s->first[k] = s->last[k] = d[k];
        s->w0min = s->w0max = live_u16(d, len, 0); s->w1min = s->w1max = live_u16(d, len, 2); s->n = 1;
        return 1;
    }
    LiveSum* s = &t[i]; int same = len == s->len;
    for (k = 0; same && k < n; ++k) same = s->last[k] == d[k];
    if (!same) ++s->changes;
    s->len = (unsigned short)len; ++s->n;
    for (k = 0; k < n; ++k) s->last[k] = d[k];
    unsigned w0 = live_u16(d, len, 0), w1 = live_u16(d, len, 2);
    if (w0 < s->w0min) s->w0min = w0; if (w0 > s->w0max) s->w0max = w0;
    if (w1 < s->w1min) s->w1min = w1; if (w1 > s->w1max) s->w1max = w1;
    return 1;
}
#endif
