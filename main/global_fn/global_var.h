#ifndef GLOBAL_VAR_H
#define GLOBAL_VAR_H

#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"


#define HUB_MAX_DEVICES         15      // = max devices on the hub Wi-Fi
#define DEVICE_ID_LEN           24      // "VA202611301"
#define TOPIC_BASE_LEN          64      // "vortex_device/wifi_valve/VA202611301"



/* ======================================================================== */
/* ================================= HUB ================================== */
/* ======================================================================== */

// Define the structure for hub identity
typedef struct {
    char hub_id[24];            // "VHUB202611001"
    char ap_ssid[32];           // hub Wi-Fi name "Vortex_VHUB202611001" (devices look for "Vortex_VHUB")
} HubIdentity;

// Define the structure for hub Wi-Fi settings
typedef struct {
    char router_ssid[32];       // router the hub connects to (internet)
    char router_pass[64];
    char ap_pass[64];           // password of the hub's own Wi-Fi
    bool set_wifi;              // true = set by the user, false = menuconfig default
} HubWifi;

typedef struct {
    char timestamp[40];
    char device_name[50];       // smart_hub.hub_name
} Hub_CmdData;



/* ======================================================================== */
/* ======================= DEVICES EXPECTED (NVS) ========================= */
/* ======================================================================== */

typedef enum {
    DEV_VALVE = 0,              // topic "wifi_valve"
    DEV_SENSOR,                 // topic "sensor_unit"
    DEV_PLUG,                   // topic "smart_plug"
    DEV_TYPE_COUNT
} DevType;

// One device the user added in the hub config
typedef struct {
    DevType type;
    char    device_id[DEVICE_ID_LEN];
} HubDeviceEntry;

// The device list saved in NVS (hub restarts after it changes)
typedef struct {
    uint8_t        count;
    HubDeviceEntry devices[HUB_MAX_DEVICES];
} HubDeviceList;



/* ======================================================================== */
/* ====================== COMMON PART OF EVERY DEVICE ===================== */
/* ======================================================================== */

typedef struct {
    DevType           type;
    char              timestamp[32];
    char              device_id[DEVICE_ID_LEN];
    bool              online;
    int64_t           last_seen_ms; 
    char              bin_version[16];              // from status
    char              topic_base[TOPIC_BASE_LEN];   // built at boot from type + id
    SemaphoreHandle_t mutex;                        // guards the whole device object
} Vortex_DevStatus;


typedef struct {
    char  timestamp[32];
    char  level[16];
    char  msg[128];
} Vortex_DevLogs;


/* ======================================================================== */
/* ================================ VALVE ================================= */
/* ======================================================================== */

// From the valve state_data
typedef struct {
    char  timestamp[32];
    bool  schedule_control;
    bool  sensor_control;
    int   angle;
    bool  is_open;
    bool  is_close;
    bool  open_limit_available;
    bool  open_limit_click;
    bool  close_limit_available;
    bool  close_limit_click;
} VA_StateData;

// From the server cmd_data
typedef struct {
    char  timestamp[32];
    bool  schedule_control;
    bool  sensor_control;
    char  name[32];
    bool  set_angle;
    int   angle;
    char  ota_version[16];
    char  ota_url[128];
} VA_CmdData;

// From the server control_data
typedef struct {
    char day[16];
    char open[12];
    char close[12];
    int  angle;    
} ScheduleInfo;
typedef struct {
    int low;                 /* "0-30"  -> low=0  */
    int high;                /*         -> high=30 */
    int angle;               /* value   -> target angle */
} SensorRule;
typedef struct {
    char  unit_id[16];
    char  sensor_id[16];
    char  sensor_name[32];
    char  last_seen[32];
    char  sensor_type[24];
    float sensor_value;      /* arrives as string "45" -> 45.0 */
} SensorData;
typedef struct {
    char         timestamp[32];
    ScheduleInfo schedule_info[10];
    int          schedule_count;
    SensorRule   sensor_rules[10];
    int          sensor_rule_count;
    SensorData   sensor_data;
} VA_ControlData;

typedef struct {
    Vortex_DevStatus    status;
    VA_StateData        state;
    Vortex_DevLogs      log;
    VA_CmdData          cmd;
    VA_ControlData      control;
} Vortex_VA;



/* ======================================================================== */
/* ============================= SENSOR UNIT ============================== */
/* ======================================================================== */

// From the sensor unit state_data
typedef struct {
    char  sensor_id[16];
    char  sensor_type[24];
    char  sensor_name[32];
    float sensor_value;
} SensorS;
typedef struct {
    char  timestamp[32];
    char  device_name[32];
    int   sensor_count;
    SensorS sensors[8];
} SU_StateData;

// From the server cmd_data
typedef struct {
    char  timestamp[32];
    char  ota_version[16];
    char  ota_url[128];
} SU_CmdData;

typedef struct {
    Vortex_DevStatus    status;
    SU_StateData        state;
    Vortex_DevLogs      log;
    SU_CmdData          cmd;
} Vortex_SU;



/* ======================================================================== */
/* ================================ PLUG ================================== */
/* ======================================================================== */

#define SP_BASES                2       // base_A, base_B

// From the plug state_data
typedef struct {
    bool    schedule_control;
    bool    sensor_control;
    char    name[20];
    bool    state;
    float   current;
} GetData_Plug;
typedef struct {
    char  timestamp[32];
    GetData_Plug base_A;
    GetData_Plug base_B;
} SP_StateData;

// From the server cmd_data
typedef struct {
    bool    schedule_control;
    bool    sensor_control;
    char    name[20];
    bool    state;
} SetData_Plug;
typedef struct {
    char  timestamp[32];
    SetData_Plug base_A;
    SetData_Plug base_B;
    char  ota_version[16];
    char  ota_url[128];
} SP_CmdData;

// From the server control_data
typedef struct {
    char day[16];
    char on[10];
    char off[10]; 
    char step[16];
} ScheduleInfo_Plug;
typedef struct {
    char                timestamp[32];
    ScheduleInfo_Plug   schedule_info[10];
    int                 schedule_count;
    SensorRule          sensor_rules[10];
    int                 sensor_rule_count;
    SensorData          sensor_data;
} ControlData_Plug;

typedef struct {
    char  timestamp[32];
    ControlData_Plug base_A;
    ControlData_Plug base_B;
} SP_ControlData;

typedef struct {
    Vortex_DevStatus    status;
    SP_StateData        state;
    Vortex_DevLogs      log;
    SP_CmdData          cmd;
    SP_ControlData      control;
} Vortex_SP;



/* ======================================================================== */
/* ======================== DECLARE GLOBAL VARIABLES ====================== */
/* ======================================================================== */

extern HubIdentity   hubIdentity;
extern HubWifi       hubWifi;
extern HubDeviceList hubDeviceList;
extern Hub_CmdData   hubCmd; 

// Created at boot from hubDeviceList: one entry per expected device
extern Vortex_VA *vortexValves;
extern int        vortexValveCount;
extern Vortex_SU *vortexSensors;
extern int        vortexSensorCount;
extern Vortex_SP *vortexPlugs;
extern int        vortexPlugCount;

#endif // GLOBAL_VAR_H