#pragma once
#include <Arduino.h>
#include <atomic>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <mbedtls/sha256.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "DeviceConfig.h"
#include "AccessCore.h"
using namespace smartlock;
inline uint64_t monotonicMs(){return esp_timer_get_time()/1000ULL;}
class DeviceClock{
 portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;int64_t base=0;uint64_t anchor=0;
public:
 void set(int64_t epoch){if(epoch<1700000000000LL)return;portENTER_CRITICAL(&mux);base=epoch;anchor=monotonicMs();portEXIT_CRITICAL(&mux);}
 int64_t now(){portENTER_CRITICAL(&mux);int64_t b=base;uint64_t a=anchor;portEXIT_CRITICAL(&mux);return b?b+(int64_t)(monotonicMs()-a):0;}
};
extern DeviceClock deviceClock;
bool decodeConfig(const String& text,Config& out,String& error);
class Storage{
 Preferences prefs;SemaphoreHandle_t mutex=nullptr;uint64_t bootId=0,sequence=0;bool ready=false;size_t eventCount=0;bool eventCountKnown=false;
 bool atomic(const String& path,const String& text);
 String read(const String& path,size_t max=MAX_CONFIG_BYTES);
 String digest(const String& text);
 String commandPath(const String& id);
public:
 bool begin();bool healthy()const{return ready;}uint64_t boot()const{return bootId;}
 bool provisioned();unsigned failures();bool lockedOut();bool security(unsigned count,bool active);
 enum class WriteResult{BUSY,STORED,FAILED};
 WriteResult tryCache(const String& json,unsigned version);
 String cached();bool cache(const String& json,unsigned version);
 bool append(const Event& e,bool online);
 String eventBatch();bool acknowledgeEvents(const String& response);
 enum class CommandReservation{BUSY,DUPLICATE,STORED,FAILED};
 CommandReservation reserveCommand(const String& raw);
 WriteResult tryUpdateCommand(const String& id,const String& state,const String& reason,unsigned slot=0);
 bool updateCommand(const String& id,const String& state,const String& reason,unsigned slot=0);
 String completion();bool acknowledgeCommand(const String& id);
 String record(const String& id);bool markReservedSlot(const String& id,unsigned slot);
 bool recoverCommands();
};
extern Storage storage;
struct FromNetwork{enum Kind{CONFIG,COMMAND,ONLINE,OFFLINE} kind;String text;};
struct DeviceStatus{bool doorKnown=false,doorOpen=false,unlocked=false;unsigned version=0;char state[24]="LOCKED";};
extern QueueHandle_t networkIncoming,statusOutgoing;
void networkBegin();
struct WorkerJob{enum Kind{PIN,ENROLL,DELETE_TEMPLATE,SYNC_FINGER_SLOTS} kind;Credential credential;std::vector<unsigned> occupiedSlots;String commandId;uint32_t token=0;char pin[11]={0};unsigned slot=0;uint64_t deadline=0;};
struct WorkerResult{enum Kind{PIN_RESULT,FINGER_FOUND,FINGER_UNKNOWN,JOB_RESULT,SENSOR_READY,SENSOR_FAILED} kind;String id,reason;uint32_t token=0;bool ok=false;unsigned slot=0;unsigned confidence=0;};
extern QueueHandle_t workerJobs,workerResults;extern bool fingerprintReady;extern std::atomic<bool> maintenanceAllowed;
void workerBegin();
