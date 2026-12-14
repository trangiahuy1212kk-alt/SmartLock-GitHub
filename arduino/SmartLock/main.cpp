#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <Keypad.h>
#include <MFRC522.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_SH110X.h>
#include <esp_task_wdt.h>
#include "Runtime.h"
#include <memory>
#include <WiFi.h>
#include <time.h>
#include "DoorDebouncer.h"
#if SMARTLOCK_RTC_DS3231
#include <RTClib.h>
RTC_DS3231 rtc;bool rtcReady=false;
#endif
#if SMARTLOCK_OLED_SH1106
using OledDisplay=Adafruit_SH1106G;
#else
using OledDisplay=Adafruit_SSD1306;
#endif
OledDisplay oledDisplay(128,64,&Wire,-1);
OledDisplay* display=&oledDisplay;
const byte ROWS=4,COLS=3;char keys[ROWS][COLS]={{'1','2','3'},{'4','5','6'},{'7','8','9'},{'*','0','#'}};
byte rowPins[ROWS]={14,27,26,25},colPins[COLS]={33,32,4};Keypad keypad(makeKeymap(keys),rowPins,colPins,ROWS,COLS);
MFRC522 reader(RFID_SS,RFID_RST);std::unique_ptr<Controller> control;
String input;bool enterPin=false,pinBusy=false,maintenance=false,oledReady=false,bootFailed=false;
uint32_t feedbackRevision=0,inputToken=0;uint64_t inputAt=0,doorChanged=0,doorBootAt=0,lastDraw=0,lastStatus=0,lastOnline=0;bool rawDoor=false,doorSensorReady=false;
String maintenanceHint;unsigned appliedVersion=0;bool cloudConfigSeen=false,configUpdating=false,fingerprintSlotsDirty=true,alarmBuzz=false,feedbackDenied=false;uint64_t feedbackUntil=0;int64_t remoteExpiry=0;
static bool readDoorOpen(){
 #if SMARTLOCK_DOOR_SENSOR_ENABLED
 return digitalRead(DOOR_PIN)==HIGH;
 #else
 return false; // Temporary bench mode: no physical door measurement.
 #endif
}
static std::atomic<bool> relayCutoffOccurred{false};
static std::atomic<bool> relayHoldUntilDoorClose{false};
static DoorDebouncer doorFilter(DOOR_SENSOR_DEBOUNCE_MS,DOOR_SENSOR_BOOT_STABLE_MS);
static void doorSensorTick(uint64_t t){
 #if SMARTLOCK_DOOR_SENSOR_ENABLED
 if(!doorFilter.update(readDoorOpen(),t))return;
 const bool first=!doorSensorReady;
 doorSensorReady=doorFilter.ready();rawDoor=doorFilter.isOpen();
 if(first){
  control->initialDoor(rawDoor,t);
  Serial.printf("DOOR_SENSOR_READY: gpio=%d door=%s Tdoor=10s\n",DOOR_PIN,rawDoor?"OPEN":"CLOSED");
 }else{
  // Mark a valid open edge before syncing a timer cutoff, so the cutoff callback cannot race and drop the relay.
  relayHoldUntilDoorClose.store(rawDoor&&control->session);
  if(rawDoor&&control->session&&relayCutoffOccurred.exchange(false)){
   control->pulseExpired(t);
   relayHoldUntilDoorClose.store(rawDoor&&control->session);
   Serial.println("RELAY_TIMER_EXPIRED: output OFF before door-open confirmation");
  }
  control->door(rawDoor,t);
 }
 #endif
}
// Cut the relay independently of file I/O, TLS and the controller enum.
static esp_timer_handle_t relayTimer=nullptr;
static portMUX_TYPE relayMux=portMUX_INITIALIZER_UNLOCKED;
static bool relayDriveOn=false;
static uint64_t relayDeadline=0;
static void relayTimerExpired(void*){
 portENTER_CRITICAL(&relayMux);
 if(relayDriveOn&&monotonicMs()>=relayDeadline&&!relayHoldUntilDoorClose.load()){
  digitalWrite(RELAY_PIN,RELAY_ACTIVE_LOW?HIGH:LOW);
  relayDriveOn=false;relayCutoffOccurred.store(true);
 }
 portEXIT_CRITICAL(&relayMux);
}
static esp_timer_handle_t doorBuzzerTimer=nullptr;
static std::atomic<bool> doorBuzzerMuted{false};
static void doorBuzzerExpired(void*){
 doorBuzzerMuted.store(true);
 #if SMARTLOCK_BUZZER_ACTIVE
 digitalWrite(BUZZER_PIN,LOW);
 #else
 noTone(BUZZER_PIN);
 #endif
}

static void buzz(bool on){
 alarmBuzz=on;
 if(doorBuzzerTimer)esp_timer_stop(doorBuzzerTimer);
 doorBuzzerMuted.store(false);
 if(on&&control&&control->heldBuzz&&!control->fault&&!control->forced){
  if(!doorBuzzerTimer||esp_timer_start_once(doorBuzzerTimer,uint64_t(DOOR_ALARM_MS)*1000)!=ESP_OK){
   // Do not leave a door-held alarm energized without its cutoff.
   doorBuzzerMuted.store(true);Serial.println("DOOR_BUZZER_TIMER_ERROR");
  }
 }
 // Apply alarm immediately; event persistence must not delay its onset.
 const bool audible=on&&!doorBuzzerMuted.load();
 #if SMARTLOCK_BUZZER_ACTIVE
 digitalWrite(BUZZER_PIN,audible?HIGH:LOW);
 #else
 if(audible)tone(BUZZER_PIN,2500);else noTone(BUZZER_PIN);
 #endif
}
static void audioTick(uint64_t t){
 const bool heldMuted=doorBuzzerMuted.load()&&control&&control->heldBuzz&&!control->fault&&!control->forced;
 bool on=(alarmBuzz&&!heldMuted)||t<feedbackUntil;
 #if SMARTLOCK_BUZZER_ACTIVE
 digitalWrite(BUZZER_PIN,on?HIGH:LOW);
 #else
 if(on)tone(BUZZER_PIN,2500);else noTone(BUZZER_PIN);
 #endif
}
static bool lockOutput(bool unlock){
 if(!unlock)relayHoldUntilDoorClose.store(false);
 if(unlock&&(!SMARTLOCK_LOCK_OUTPUT_ENABLED||!relayTimer||!doorSensorReady||!control||!control->doorKnown||(control->doorOpen&&!relayHoldUntilDoorClose.load())||
    (SMARTLOCK_CLOUD_ENABLED&&control->config.demo)||(remoteExpiry&&deviceClock.now()>=remoteExpiry))){
  Serial.println("RELAY_BLOCKED: driver/door/config/command not ready");return false;
 }
 if(relayTimer)esp_timer_stop(relayTimer);
 const int level=(unlock!=RELAY_ACTIVE_LOW)?HIGH:LOW;
 portENTER_CRITICAL(&relayMux);
 relayDriveOn=unlock;relayCutoffOccurred.store(false);
 relayDeadline=unlock?monotonicMs()+control->config.settings.unlockMs:0;
 digitalWrite(RELAY_PIN,level);
 portEXIT_CRITICAL(&relayMux);
 if(unlock&&!relayHoldUntilDoorClose.load()&&esp_timer_start_once(relayTimer,uint64_t(control->config.settings.unlockMs)*1000)!=ESP_OK){
  portENTER_CRITICAL(&relayMux);relayDriveOn=false;digitalWrite(RELAY_PIN,RELAY_ACTIVE_LOW?HIGH:LOW);portEXIT_CRITICAL(&relayMux);
  Serial.println("RELAY_TIMER_ERROR: output returned OFF");return false;
 }
 static int previous=-1;
 if(previous!=level){Serial.printf("RELAY_OUTPUT: gpio=%d unlock=%d level=%s\n",RELAY_PIN,unlock,level==LOW?"LOW":"HIGH");previous=level;}
 return true;
}
static void clearInput(){input="";enterPin=false;pinBusy=false;++inputToken;}
static void submitWorker(WorkerJob* job){if(!workerJobs||xQueueSend(workerJobs,&job,0)!=pdTRUE){delete job;control->cancel("WORKER_BUSY");pinBusy=false;}}
static void keypadTick(char key,uint64_t t){
 if(!key||!doorSensorReady||!control->doorKnown||configUpdating||maintenance||control->session||control->fault||control->state==State::LOCKOUT||control->state==State::ALARM)return;
 if(key=='*'){control->cancel();clearInput();return;}if(pinBusy)return;
 if(key=='#'){
  if(input.isEmpty())return;
  if(!enterPin){String uid="U"+input;input="";if(uid.length()!=4){control->hint="ENTER_3_DIGIT_USER";return;}if(control->beginPin(uid.c_str(),t)){enterPin=true;inputAt=t;}return;}
  if(input.length()<6){control->wrong("INVALID_PIN_LENGTH","PIN",t);clearInput();return;}
  const auto* credential=control->pin(control->sessionUser);if(!credential){control->cancel("PIN_REMOVED");clearInput();return;}
  if(!control->submitPin(t)){clearInput();return;}
  auto* job=new WorkerJob{};job->kind=WorkerJob::PIN;job->credential=*credential;job->token=++inputToken;strlcpy(job->pin,input.c_str(),sizeof(job->pin));input="";pinBusy=true;control->hint="VERIFYING_PIN";submitWorker(job);return;
 }
 if(key>='0'&&key<='9'){if(input.isEmpty())inputAt=t;unsigned limit=enterPin?10:3;if(input.length()<limit)input+=key;}
}
static void readerTick(uint64_t t){
 if(!doorSensorReady||!control->doorKnown||configUpdating||maintenance||pinBusy||control->fault||control->session||control->state==State::LOCKOUT||control->state==State::ALARM)return;
 if(!reader.PICC_IsNewCardPresent()||!reader.PICC_ReadCardSerial())return;String uid;for(byte i=0;i<reader.uid.size;i++){char h[3];snprintf(h,sizeof(h),"%02X",reader.uid.uidByte[i]);uid+=h;}reader.PICC_HaltA();reader.PCD_StopCrypto1();
 const auto* c=control->byUid(uid.c_str());if(c){control->accept(c->id,"RFID",t);clearInput();if(control->state==State::AUTHENTICATING){enterPin=true;inputAt=t;}}
 else {control->wrong("UNKNOWN_RFID","RFID",t);clearInput();}
}
// Retry only persistence of a completed job; never repeat AS608 actuation.
static void syncFingerprintSlots(){
 if(!fingerprintSlotsDirty||!workerJobs||!control)return;
 auto* job=new WorkerJob{};job->kind=WorkerJob::SYNC_FINGER_SLOTS;job->token=appliedVersion;
 // Active slots first, then revoked/enrolled slots for accurate denial reasons.
 for(bool active:{true,false})for(const auto& c:control->config.credentials)
  if(c.type=="FINGERPRINT"&&c.deviceId==DEVICE_ID&&(c.state=="ACTIVE")==active)job->occupiedSlots.push_back(c.templateId);
 if(xQueueSend(workerJobs,&job,0)==pdTRUE)fingerprintSlotsDirty=false;
 else delete job; // Queue busy: retry next loop; never block keypad/OLED.
}
static bool finishFingerprintJob(const WorkerResult& result){
 auto saved=storage.tryUpdateCommand(result.id,result.ok?"EXECUTED":"FAILED",result.reason,result.slot);
 if(saved==Storage::WriteResult::BUSY){
  maintenanceHint="SAVING RESULT...";
  Serial.println("JOB_WAIT: storage busy; retaining sensor result");return false;
 }
 if(saved==Storage::WriteResult::FAILED){Serial.println("JOB_ERROR: cannot persist sensor result");control->storageFault();}
 else{
  Serial.printf("JOB_SAVED: id=%s reason=%s\n",result.id.c_str(),result.reason.c_str());
  control->event("SYSTEM",result.ok?"INFO":"DENIED",result.reason.c_str());
 }
 maintenance=false;maintenanceAllowed.store(false);maintenanceHint="";return true;
}
static void workerTick(uint64_t t){
 static WorkerResult* pendingResult=nullptr;static uint64_t retryAt=0;
 if(pendingResult){
  if(t<retryAt)return;
  if(!finishFingerprintJob(*pendingResult)){retryAt=t+250;return;}
  delete pendingResult;pendingResult=nullptr;
 }
 WorkerResult* r=nullptr;while(workerResults&&xQueueReceive(workerResults,&r,0)==pdTRUE){
 if(r->kind==WorkerResult::SENSOR_READY)fingerprintReady=true;
 else if(r->kind==WorkerResult::SENSOR_FAILED){fingerprintReady=false;control->event("SYSTEM","INFO",r->reason.c_str());}
 else if(r->kind==WorkerResult::PIN_RESULT){if(pinBusy&&r->token==inputToken&&control->state==State::AUTHENTICATING){pinBusy=false;if(r->ok)control->accept(r->id.c_str(),"PIN",t);else if(r->reason=="CRYPTO_ERROR"){control->event("SYSTEM","DENIED","CRYPTO_ERROR");control->systemFault("CRYPTO_ERROR");}else control->wrong("INVALID_PIN","PIN",t);clearInput();}}
 else if(r->kind==WorkerResult::JOB_RESULT){
  if(r->reason=="REMOVE_FINGER")maintenanceHint="REMOVE THEN PLACE FINGER";
  else if(!finishFingerprintJob(*r)){pendingResult=r;retryAt=t+250;return;}
 }
 else if(!configUpdating&&!maintenance&&!pinBusy&&control->available()){
  if(r->kind==WorkerResult::FINGER_UNKNOWN){Serial.println("FINGER_SCAN: sensor=NO_MATCH");control->wrong("UNKNOWN_FINGERPRINT","FINGERPRINT",t);}
  if(r->kind==WorkerResult::FINGER_FOUND){const auto* c=control->fingerprint(r->slot,DEVICE_ID);Serial.printf("FINGER_SCAN: sensor=MATCH slot=%u linked=%d confidence=%u config=%u\n",r->slot,c!=nullptr,r->confidence,appliedVersion);if(c){control->accept(c->id,"FINGERPRINT",t);clearInput();if(control->state==State::AUTHENTICATING){enterPin=true;inputAt=t;}}else control->wrong("FINGERPRINT_NOT_LINKED","FINGERPRINT",t);}
 }delete r;
 }}
static bool command(const String& raw,uint64_t t){
 if(configUpdating)return false;
 DynamicJsonDocument d(4096);if(deserializeJson(d,raw))return true;String id=d["commandId"]|"",type=d["type"]|"",device=d["deviceId"]|"";int64_t expiry=d["expiresAt"]|int64_t(0);
 if(id.isEmpty()||device!=DEVICE_ID||String(d["state"]|"")!="CLAIMED"||String(d["nonce"]|id.c_str())!=id)return true;
 auto reservation=storage.reserveCommand(raw);
 if(reservation==Storage::CommandReservation::BUSY){Serial.println("COMMAND_WAIT: storage busy; retaining command");return false;}
 if(reservation==Storage::CommandReservation::DUPLICATE)return true;
 if(reservation==Storage::CommandReservation::FAILED){Serial.println("COMMAND_ERROR: reserveCommand failed; fingerprint job not started");control->storageFault();return true;}
 Serial.printf("COMMAND_RECEIVED: id=%s type=%s\n",id.c_str(),type.c_str());
 if(d["recoveryOnly"]==true){
  if(!storage.updateCommand(id,"FAILED","DEVICE_RESTART_BEFORE_RESULT"))control->storageFault();
  Serial.println("COMMAND_RECOVERY: old claimed command marked failed; no actuation");return true;
 }
 if(!deviceClock.now()||expiry<=deviceClock.now()){storage.updateCommand(id,"FAILED","COMMAND_EXPIRED_OR_TIME_UNTRUSTED");return true;}
 if((d["requiredConfigVersion"]|0)>appliedVersion){Serial.println("COMMAND_REJECTED: CONFIG_NOT_READY");storage.updateCommand(id,"FAILED","CONFIG_NOT_READY");return true;}
 const bool remoteUnlock=type=="REMOTE_UNLOCK";
 String denied;
 if(!remoteUnlock&&!control->online)denied="BACKEND_UNAVAILABLE";
 else if(maintenance)denied="MAINTENANCE_ACTIVE";
 else if(pinBusy)denied="AUTHENTICATION_BUSY";
 else if(control->state!=State::LOCKED)denied="SYSTEM_NOT_LOCKED";
 else if(!control->available())denied=control->doorOpen?"DOOR_OPEN":control->fault?"SYSTEM_FAULT":control->session?"ACCESS_SESSION_ACTIVE":control->lockoutActive?"LOCKOUT":"DEVICE_NOT_READY";
 if(!denied.isEmpty()){
  Serial.printf("COMMAND_REJECTED: type=%s reason=%s state=%s doorKnown=%d doorOpen=%d fault=%d session=%d online=%d\n",type.c_str(),denied.c_str(),stateName(control->state),control->doorKnown,control->doorOpen,control->fault,control->session,control->online);
  storage.updateCommand(id,"FAILED",denied);return true;
 }
 if(remoteUnlock){
  // A CLAIMED command arrived over the authenticated backend connection. Refresh
  // the local online flag; physical/system preconditions are checked independently above.
  if(!control->online){control->online=true;Serial.println("REMOTE_UNLOCK: online state refreshed from authenticated claim");}
  remoteExpiry=expiry;bool ok=control->remote(t);remoteExpiry=0;
  String resultReason=ok?"OK":String(control->hint.c_str());if(resultReason.isEmpty())resultReason="UNLOCK_DENIED";
  Serial.printf("REMOTE_UNLOCK_RESULT: %s reason=%s state=%s relay=%d door=%s\n",ok?"EXECUTED":"FAILED",resultReason.c_str(),stateName(control->state),control->unlocked,control->doorOpen?"OPEN":"CLOSED");
  if(!storage.updateCommand(id,ok?"EXECUTED":"FAILED",resultReason))control->storageFault();return true;
 }
 if(type!="ENROLL_FINGERPRINT"&&type!="DELETE_FINGERPRINT"){storage.updateCommand(id,"FAILED","UNSUPPORTED_COMMAND");return true;}
 if(!fingerprintReady){storage.updateCommand(id,"FAILED","AS608_UNAVAILABLE");return true;}
 auto* job=new WorkerJob{};job->kind=type=="ENROLL_FINGERPRINT"?WorkerJob::ENROLL:WorkerJob::DELETE_TEMPLATE;job->commandId=id;job->slot=d["templateId"]|0;job->deadline=t+120000;
 if(job->kind==WorkerJob::DELETE_TEMPLATE){const auto* c=control->credential(String(d["credentialId"]|"").c_str());if(!c||c->type!="FINGERPRINT"||c->state!="REVOKED"||c->deviceId!=DEVICE_ID||c->templateId!=job->slot){delete job;storage.updateCommand(id,"FAILED","CREDENTIAL_DELETE_STATE_DENIED");return true;}}
 if(job->kind==WorkerJob::DELETE_TEMPLATE&&(job->slot<1||job->slot>162)){delete job;storage.updateCommand(id,"FAILED","INVALID_TEMPLATE_ID");return true;}
 if(job->kind==WorkerJob::ENROLL&&!control->user(String(d["userId"]|"").c_str())){delete job;storage.updateCommand(id,"FAILED","UNKNOWN_USER");return true;}
 for(const auto& c:control->config.credentials)if(c.type=="FINGERPRINT"&&c.deviceId==DEVICE_ID)job->occupiedSlots.push_back(c.templateId);
 maintenance=true;maintenanceAllowed.store(true);maintenanceHint="PLACE FINGER - SAMPLE 1";
 if(xQueueSend(workerJobs,&job,0)!=pdTRUE){delete job;maintenance=false;maintenanceAllowed.store(false);storage.updateCommand(id,"FAILED","WORKER_BUSY");}
 return true;
}
static bool applyNetworkConfig(const String& raw,uint64_t t){Config cfg;String error;if(decodeConfig(raw,cfg,error)){DynamicJsonDocument time(256); // Extract server time without keeping a second full document.
  StaticJsonDocument<64> filter;filter["serverTime"]=true;deserializeJson(time,raw,DeserializationOption::Filter(filter));deviceClock.set(time["serverTime"]|int64_t(0));
 #if SMARTLOCK_RTC_DS3231
 if(rtcReady&&deviceClock.now())rtc.adjust(DateTime(uint32_t(deviceClock.now()/1000)));
 #endif
  if(cfg.version>appliedVersion||(!cloudConfigSeen&&cfg.version==appliedVersion)){configUpdating=true;clearInput();
   auto result=storage.tryCache(raw,cfg.version);
   if(result==Storage::WriteResult::BUSY){Serial.printf("CONFIG_WAIT: version=%u storage busy; retrying\n",cfg.version);return false;}
   if(result==Storage::WriteResult::FAILED){Serial.printf("CONFIG_ERROR: version=%u persistent write failed\n",cfg.version);configUpdating=false;control->storageFault();return true;}
   control->apply(std::move(cfg),t);appliedVersion=control->config.version;cloudConfigSeen=true;configUpdating=false;fingerprintSlotsDirty=true;
   Serial.printf("CONFIG_APPLIED: version=%u\n",appliedVersion);control->event("SYSTEM","INFO","CONFIG_APPLIED");}
 }else control->event("SYSTEM","DENIED",error.c_str());
 configUpdating=false;return true;
}
static void networkTick(uint64_t t){
 static FromNetwork* deferred=nullptr;static uint64_t retryAt=0;
 if(deferred){
  if(t<retryAt)return;
  bool handled=deferred->kind==FromNetwork::CONFIG?applyNetworkConfig(deferred->text,t):command(deferred->text,t);
  if(!handled){retryAt=t+250;return;}
  delete deferred;deferred=nullptr;
 }
 FromNetwork* m=nullptr;while(networkIncoming&&xQueueReceive(networkIncoming,&m,0)==pdTRUE){
 if(m->kind==FromNetwork::ONLINE){lastOnline=t;if(!control->online){control->online=true;control->event("SYSTEM","INFO",m->text.c_str());}}
 else if(m->kind==FromNetwork::OFFLINE){if(control->online||m->text=="CLOUD_DISABLED"){control->online=false;control->event("SYSTEM","INFO",m->text.c_str());}}
 else if(m->kind==FromNetwork::CONFIG&&!applyNetworkConfig(m->text,t)){deferred=m;retryAt=t+250;break;}
 else if(m->kind==FromNetwork::COMMAND&&!command(m->text,t)){deferred=m;retryAt=t+250;break;}delete m;
 }}
#include "OledSupport.h"
// Clear only an idle screen hint, never a fault, lockout, or failure counter.
static void idleHintTick(uint64_t t){
 static String previous;static uint64_t since=0;static uint32_t revision=0;
 if(!control||!doorSensorReady||maintenance||configUpdating||pinBusy||!input.isEmpty()||control->fault||control->session||control->state!=State::LOCKED){previous="";return;}
 String hint(control->hint.c_str());
 if(hint=="READY"){previous="";return;}
 if(previous!=hint||revision!=feedbackRevision){previous=hint;revision=feedbackRevision;since=t;return;}
 // Allow one complete scrolling pass for long messages before returning READY.
 uint64_t duration=std::max<uint64_t>(5000,2800ULL+(hint.length()>21?hint.length()-21:0)*300ULL);
 if(t-since>=duration){control->hint="READY";previous="";}
}
static void draw(uint64_t t){
 if(t-lastDraw<200)return;lastDraw=t;
 if(!oledReady&&!oledBegin(t))return;
 display->clearDisplay();display->setTextColor(1);display->setTextSize(1);
 if(bootFailed){oledLine(0,"SYSTEM INIT ERROR",t);oledLine(1,"See Serial Monitor",t);oledPresent(t);return;}
 unsigned count=control->remainingAuth(t);if(!count)count=control->remainingLockout(t);if(!count)count=control->remainingDoor(t);if(!count)count=control->remainingDoorAlarm(t);
 if(!count&&!input.isEmpty()&&!enterPin)count=t-inputAt<control->config.settings.authMs?(control->config.settings.authMs-(t-inputAt)+999)/1000:0;
 String status=!doorSensorReady?"DOOR NOT READY":configUpdating?"SYNC AUTH":maintenance?"ENROLL/DELETE":pinBusy?"VERIFYING PIN":stateName(control->state);
 if(count)status+=" "+String(count)+"s";
 oledLine(0,status,t);
 oledLine(1,configUpdating?String("Waiting for sync"):maintenance?maintenanceHint:String(control->hint.c_str()),t);
 oledLine(2,!SMARTLOCK_DOOR_SENSOR_ENABLED?"Door: SENSOR OFF":!doorSensorReady?"Door: CHECKING":control->doorOpen?"Door: OPEN":"Door: CLOSED",t);
 oledLine(3,control->online?"Network: ONLINE":"Network: OFFLINE",t);
 String entry;
 if(pinBusy)entry="Checking PIN...";
 else if(enterPin){entry="PIN: ";for(unsigned i=0;i<input.length();i++)entry+='*';}
 else entry="User: "+input;
 oledLine(4,entry,t);
 String footer=deviceClock.now()?"Time:OK ":"Time:-- ";footer+=fingerprintReady?"FP:OK":"FP:--";
 oledLine(5,footer,t);oledPresent(t);
}
static void bootTrace(const char* stage){
 #if SMARTLOCK_BOOT_TRACE
 Serial.printf("BOOT_STAGE: %s heap=%u\n",stage,ESP.getFreeHeap());
 if(oledReady){display->clearDisplay();display->setTextColor(1);display->setTextSize(1);uint64_t t=monotonicMs();oledLine(0,"SMARTLOCK DOOR V5",t);oledLine(1,stage,t);oledLine(2,"Starting...",t);oledPresent(t);}
 delay(1500);
 #endif
 if(esp_task_wdt_status(nullptr)==ESP_OK)esp_task_wdt_reset();
}
void setup(){
 digitalWrite(RELAY_PIN,RELAY_ACTIVE_LOW?HIGH:LOW);pinMode(RELAY_PIN,OUTPUT);
 esp_timer_create_args_t relayArgs={};relayArgs.callback=relayTimerExpired;relayArgs.name="lock-cutoff";
 const bool relayTimerReady=esp_timer_create(&relayArgs,&relayTimer)==ESP_OK;
 esp_timer_create_args_t buzzerArgs={};buzzerArgs.callback=doorBuzzerExpired;buzzerArgs.name="door-buzzer";
 const bool buzzerTimerReady=esp_timer_create(&buzzerArgs,&doorBuzzerTimer)==ESP_OK;
 Serial.begin(115200);delay(500);Serial.printf("SMARTLOCK_DOOR_V5_STORAGE_FIX1: Tdoor=10s, GPIO%d sensor enabled=%d\n",DOOR_PIN,SMARTLOCK_DOOR_SENSOR_ENABLED);oledBegin(monotonicMs());bootTrace("1 OLED ONLY");
 digitalWrite(RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW);
pinMode(RELAY_PIN, OUTPUT);

digitalWrite(BUZZER_PIN, LOW);
pinMode(BUZZER_PIN, OUTPUT);

// Không sử dụng LED trạng thái phụ.
 #if SMARTLOCK_DOOR_SENSOR_ENABLED
 pinMode(DOOR_PIN, INPUT_PULLUP); // GPIO13 dùng pull-up nội.
 #endif
 bootTrace("2 GPIO READY");SPI.begin(SPI_SCK,SPI_MISO,SPI_MOSI);reader.PCD_Init();bootTrace("3 SPI RFID READY");esp_task_wdt_init(15,true);esp_task_wdt_add(nullptr);
 if(!storage.begin()){bootFailed=true;Serial.println("STORAGE_INIT_FAILED: initial uploadfs required, do not auto-format.");draw(monotonicMs());return;}
 bootTrace("4 STORAGE READY");String raw=storage.cached();if(raw.isEmpty()&&!storage.provisioned()){File f=LittleFS.open("/bootstrap.json","r");if(f)raw=f.readString();}
 Config cfg;String error;if(raw.isEmpty()||!decodeConfig(raw,cfg,error)){bootFailed=true;Serial.printf("CONFIG_INIT_FAILED: reason=%s bytes=%u provisioned=%d bootstrapExists=%d freeHeap=%u largestBlock=%u\n",raw.isEmpty()?"CONFIG_EMPTY":error.c_str(),unsigned(raw.length()),storage.provisioned(),LittleFS.exists("/bootstrap.json"),ESP.getFreeHeap(),ESP.getMaxAllocHeap());draw(monotonicMs());return;}
 if(!storage.provisioned()&&!storage.cache(raw,cfg.version)){bootFailed=true;return;}
 #if SMARTLOCK_RTC_DS3231
 rtcReady=rtc.begin();if(rtcReady&&!rtc.lostPower())deviceClock.set(int64_t(rtc.now().unixtime())*1000);
 #endif
 bootTrace("5 CONFIG READY");if(DEMO_EPOCH_MS)deviceClock.set(DEMO_EPOCH_MS);
 #if !SMARTLOCK_CLOUD_ENABLED
 if(strlen(WIFI_SSID)){WiFi.mode(WIFI_STA);WiFi.begin(WIFI_SSID,WIFI_PASSWORD);configTime(0,0,"pool.ntp.org","time.google.com");}
 #endif
 bootTrace("6 WIFI STARTED");control.reset(new Controller({[](const Event& e){bool ok=storage.append(e,control&&control->online);if(!ok)Serial.println("EVENT_ERROR: persistence failed; entering STORAGE_ERROR");if(ok&&(e.result=="GRANTED"||e.result=="DENIED")){++feedbackRevision;feedbackDenied=e.result=="DENIED";feedbackUntil=monotonicMs()+(feedbackDenied?100:150);}return ok;},lockOutput,buzz,[](unsigned n,bool l){return storage.security(n,l);},[]{return deviceClock.now();},[]{return monotonicMs();}}));
  #if SMARTLOCK_BOOT_TRACE
 Serial.println("BOOT_DETAIL: CONTROLLER_CREATED");
 #endif
 control->config=std::move(cfg);appliedVersion=control->config.version;rawDoor=readDoorOpen();doorChanged=doorBootAt=monotonicMs();doorSensorReady=false;
 #if SMARTLOCK_BOOT_TRACE
 Serial.println("BOOT_DETAIL: CONFIG_ATTACHED");
 #endif
 unsigned savedFailures=storage.failures();bool savedLockout=storage.lockedOut();
 #if SMARTLOCK_BOOT_TRACE
 Serial.println("BOOT_DETAIL: SECURITY_READ; entering control.boot");
 #endif
 control->boot(false,savedFailures,savedLockout,monotonicMs(),false);bootTrace("7 CONTROL READY");workerBegin();networkBegin();bootTrace("8 WORKERS STARTED");
 if(!SMARTLOCK_DOOR_SENSOR_ENABLED)Serial.println("DOOR_SENSOR_DISABLED: physical state UNKNOWN; access denied until sensor enabled.");
 if(!relayTimerReady)control->systemFault("RELAY_TIMER_ERROR");
 if(!buzzerTimerReady)control->systemFault("BUZZER_TIMER_ERROR");
 if(!workerJobs||!workerResults||!networkIncoming||!statusOutgoing)control->storageFault();Serial.printf("SmartLock firmware ready. cloud=%s lockOutput=%s\n",SMARTLOCK_CLOUD_ENABLED?"ON":"OFF",SMARTLOCK_LOCK_OUTPUT_ENABLED?"ON":"OFF");
}
void loop(){esp_task_wdt_reset();uint64_t t=monotonicMs();time_t synced=time(nullptr);if(!deviceClock.now()&&synced>1700000000)deviceClock.set(int64_t(synced)*1000);if(bootFailed){draw(t);delay(5);return;}
 if(relayCutoffOccurred.exchange(false)){control->pulseExpired(t);Serial.println("RELAY_TIMER_EXPIRED: output OFF");}
 doorSensorTick(t);
 maintenanceAllowed.store(maintenance&&doorSensorReady&&!control->doorOpen&&!control->fault);control->tick(t);if(control->online&&t-lastOnline>20000){control->online=false;control->event("SYSTEM","INFO","BACKEND_UNAVAILABLE");}
 if(enterPin&&control->state!=State::AUTHENTICATING)clearInput();if(!enterPin&&!input.isEmpty()&&t-inputAt>=control->config.settings.authMs)clearInput();
 keypadTick(keypad.getKey(),t);readerTick(t);workerTick(t);networkTick(t);syncFingerprintSlots();
idleHintTick(t);
audioTick(t);
 if(t-lastStatus>=100){lastStatus=t;DeviceStatus s;s.doorKnown=doorSensorReady&&control->doorKnown;s.doorOpen=control->doorOpen;s.unlocked=control->unlocked;s.version=appliedVersion;strlcpy(s.state,!doorSensorReady?"DOOR_NOT_READY":configUpdating?"CONFIG_SYNC":maintenance?"MAINTENANCE":stateName(control->state),sizeof(s.state));if(statusOutgoing)xQueueOverwrite(statusOutgoing,&s);}draw(t);delay(2);
}




