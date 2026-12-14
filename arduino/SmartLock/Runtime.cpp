#include "Runtime.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <esp_task_wdt.h>
DeviceClock deviceClock;Storage storage;
static bool key(const char* s){if(!s||!s[0]||strlen(s)>80)return false;for(;*s;++s)if(!isalnum((unsigned char)*s)&&*s!='_'&&*s!='-')return false;return true;}
static bool hex(const std::string& s,unsigned n){if(s.size()!=n)return false;for(char c:s)if(!isxdigit((unsigned char)c))return false;return true;}
bool decodeConfig(const String& text,Config& out,String& error){
 if(text.length()>MAX_CONFIG_BYTES){error="CONFIG_TOO_LARGE";return false;}DynamicJsonDocument d(std::min<size_t>(MAX_CONFIG_BYTES*3,text.length()*3+4096));DeserializationError parseError=deserializeJson(d,text);if(parseError){error=String("CONFIG_INVALID_JSON:")+parseError.c_str();return false;}
 if(!d["version"].is<unsigned>()||!d["users"].is<JsonObject>()||!d["credentials"].is<JsonObject>()){error="CONFIG_SCHEMA";return false;}
 if(d["deviceId"].is<const char*>()&&String(d["deviceId"].as<const char*>())!=DEVICE_ID){error="CONFIG_WRONG_DEVICE";return false;}
 Config result;result.demo=d["bootstrapDemo"]|false;result.version=d["version"].as<unsigned>();auto settings=d["settings"].as<JsonObject>();
 unsigned a=settings["authTimeoutSeconds"]|20,u=settings["unlockSeconds"]|5,n=settings["maxFailedAttempts"]|3,l=settings["lockoutSeconds"]|30,h=settings["doorHeldOpenSeconds"]|10;
 if(a<5||a>120||u<1||u>30||n<3||n>10||l<10||l>3600||h<5||h>600){error="CONFIG_SETTINGS";return false;}result.settings={a*1000,u*1000,l*1000,DOOR_HELD_OPEN_MS,n};
 unsigned wait=settings["waitForOpenSeconds"]|u;
 if(wait<1||wait>120){error="CONFIG_WAIT_OPEN";return false;}
 result.settings.waitOpenMs=wait*1000;
 if(h!=10){
  static unsigned lastVersion=~0u,lastRequested=0;
  if(lastVersion!=result.version||lastRequested!=h){
   Serial.printf("DOOR_POLICY_OVERRIDE: version=%u requested=%us effective=10s; update dashboard settings to 10s\n",result.version,h);
   lastVersion=result.version;lastRequested=h;
  }
 }
 for(JsonPair kv:d["users"].as<JsonObject>()){
  JsonObject j=kv.value().as<JsonObject>();User x;x.id=j["id"]|"";x.name=j["name"]|"";x.role=j["role"]|"";x.enabled=j["enabled"]|false;x.policy=j["policy"]|"";x.pair=j["factorPair"]|"";x.from=j["validFrom"]|int64_t(0);x.until=j["validUntil"]|int64_t(0);x.mask=j["schedule"]["daysMask"]|0;x.start=j["schedule"]["startMinute"]|0;x.end=j["schedule"]["endMinute"]|0;
  if(x.id.size()!=4||x.id[0]!='U'||!isdigit(x.id[1])||!isdigit(x.id[2])||!isdigit(x.id[3])||x.id!=kv.key().c_str()||x.name.empty()||x.until<=x.from||x.mask<1||x.mask>127||x.end>1440||x.end<=x.start||String(j["schedule"]["timezone"]|"")!="Asia/Ho_Chi_Minh"||(x.policy!="SINGLE_FACTOR"&&x.policy!="TWO_FACTOR")||(x.policy=="SINGLE_FACTOR"?x.pair!="NONE":x.pair!="RFID_PIN"&&x.pair!="FINGERPRINT_PIN")){error="CONFIG_USER";return false;}result.users.push_back(x);if(result.users.size()>40){error="TOO_MANY_USERS";return false;}
 }
 for(JsonPair kv:d["credentials"].as<JsonObject>()){
  JsonObject j=kv.value().as<JsonObject>();Credential c;c.id=kv.key().c_str();c.userId=j["userId"]|"";c.type=j["type"]|"";c.state=j["state"]|"";c.uid=j["uid"]|"";c.deviceId=j["deviceId"]|"";c.templateId=j["templateId"]|0;c.from=j["validFrom"]|int64_t(0);c.until=j["validUntil"]|int64_t(0);
  if(c.type=="FINGERPRINT"&&c.deviceId!=DEVICE_ID)continue;
  if(!key(c.id.c_str())||c.until<=c.from||(c.state!="ACTIVE"&&c.state!="ENROLLED"&&c.state!="REVOKED")||std::none_of(result.users.begin(),result.users.end(),[&](const User& u){return u.id==c.userId;})){error="CONFIG_CREDENTIAL";return false;}
  if(c.type=="RFID") {if(!hex(c.uid,8)&&!hex(c.uid,14)&&!hex(c.uid,20)){error="CONFIG_RFID";return false;}}
  else if(c.type=="PIN") {JsonObject v=d["pinVerifiers"][c.id.c_str()].as<JsonObject>();c.saltHex=v["saltHex"]|"";c.hashHex=v["hashHex"]|"";c.iterations=v["iterations"]|0;if(String(v["algorithm"]|"")!="PBKDF2_HMAC_SHA256"||c.saltHex.size()<16||c.saltHex.size()>128||c.saltHex.size()%2||!hex(c.saltHex,c.saltHex.size())||!hex(c.hashHex,64)||c.iterations<10000||c.iterations>500000){error="CONFIG_PIN";return false;}}
  else if(c.type=="FINGERPRINT"){if(c.templateId<1||c.templateId>162){error="CONFIG_TEMPLATE";return false;}}
  else {error="CONFIG_TYPE";return false;}
  for(const auto& existing:result.credentials){if((c.type=="RFID"&&existing.type==c.type&&existing.uid==c.uid)||(c.type=="PIN"&&existing.type==c.type&&existing.userId==c.userId)||(c.type=="FINGERPRINT"&&existing.type==c.type&&existing.templateId==c.templateId)){error="CONFIG_DUPLICATE_CREDENTIAL";return false;}}
  result.credentials.push_back(c);if(result.credentials.size()>100){error="TOO_MANY_CREDENTIALS";return false;}
 }
 out=std::move(result);return true;
}
// Flash operations can briefly overlap with the network sync task.  Give the
// owner time to finish instead of turning a transient contention into a
// controller-wide STORAGE_ERROR.
struct Guard{SemaphoreHandle_t m;bool ok;const char* op;uint64_t acquiredAt=0;Guard(SemaphoreHandle_t x,const char* operation):m(x),ok(false),op(operation){
  if(x){for(unsigned attempt=0;attempt<3&&!ok;attempt++){ok=xSemaphoreTake(x,pdMS_TO_TICKS(250));if(!ok){if(esp_task_wdt_status(nullptr)==ESP_OK)esp_task_wdt_reset();vTaskDelay(pdMS_TO_TICKS(10));}}}
  if(ok)acquiredAt=monotonicMs();
  if(!ok)Serial.printf("STORAGE_ERROR: op=%s reason=MUTEX_TIMEOUT mutexPresent=%d retries=3\n",operation,x!=nullptr);
}~Guard(){if(ok){uint64_t elapsed=monotonicMs()-acquiredAt;xSemaphoreGive(m);if(elapsed>=100)Serial.printf("STORAGE_SLOW: op=%s heldMs=%u\n",op,unsigned(elapsed));}}};
bool Storage::atomic(const String& path,const String& text){
 // Uploaded LittleFS image has name_max=32. Keep temp basename at 28.
 String tmp=path.substring(0,path.lastIndexOf('/')+1)+digest(path).substring(0,24)+".tmp";File f=LittleFS.open(tmp,"w");
 if(!f){int openError=errno;Serial.printf("STORAGE_ERROR: op=atomic reason=OPEN_FAILED path=%s errno=%d free=%u\n",path.c_str(),openError,unsigned(LittleFS.totalBytes()-LittleFS.usedBytes()));return false;}
 size_t written=f.print(text);f.flush();f.close();
 if(written!=text.length()){Serial.printf("STORAGE_ERROR: op=atomic reason=SHORT_WRITE path=%s expected=%u written=%u\n",path.c_str(),unsigned(text.length()),unsigned(written));LittleFS.remove(tmp);return false;}
 if(!LittleFS.rename(tmp,path)){Serial.printf("STORAGE_ERROR: op=atomic reason=RENAME_FAILED path=%s free=%u\n",path.c_str(),unsigned(LittleFS.totalBytes()-LittleFS.usedBytes()));return false;}
 return true;
}
String Storage::read(const String& path,size_t max){
 File f=LittleFS.open(path,"r");if(!f||f.isDirectory()||f.size()>max)return "";
 size_t remaining=f.size();String s;if(!s.reserve(remaining))return "";
 char buffer[256];
 // File is finite: read its known size, never Stream::readString(), which can
 // wait for a Stream timeout at EOF while holding the storage mutex.
 while(remaining){size_t count=std::min<size_t>(remaining,sizeof(buffer));int n=f.read((uint8_t*)buffer,count);
  if(n<=0||!s.concat(buffer,(unsigned)n))return "";remaining-=size_t(n);
 }
 f.close();return s;
}
String Storage::digest(const String& text){uint8_t hash[32];mbedtls_sha256_ret((const uint8_t*)text.c_str(),text.length(),hash,0);String s;for(uint8_t b:hash){char part[3];snprintf(part,sizeof(part),"%02x",b);s+=part;}return s;}
String Storage::commandPath(const String& id){
 // Keep compatibility with existing journals on images supporting long names.
 String legacy="/journal/"+id+".json";
 if(LittleFS.exists(legacy))return legacy;
 // 128-bit filename; original full commandId remains inside the JSON record.
 return "/journal/"+digest(id).substring(0,32);
}
bool Storage::begin(){mutex=xSemaphoreCreateMutex();if(!mutex||!LittleFS.begin(false,"/littlefs",10,"littlefs")||!prefs.begin("smartlock",false))return false;for(const char* path:{"/events","/journal"}){
 if(!LittleFS.mkdir(path)){Serial.printf("STORAGE_ERROR: op=begin reason=MKDIR_FAILED path=%s\n",path);return false;}
 File dir=LittleFS.open(path);if(!dir||!dir.isDirectory()){Serial.printf("STORAGE_ERROR: op=begin reason=NOT_DIRECTORY path=%s\n",path);return false;}
}bootId=prefs.getULong64("boot",0)+1;if(prefs.putULong64("boot",bootId)!=8)return false;ready=true;return recoverCommands();}
bool Storage::provisioned(){return prefs.getBool("configured",false)||LittleFS.exists("/cache-a")||LittleFS.exists("/cache-b");}
unsigned Storage::failures(){return prefs.getUInt("failures",0);}bool Storage::lockedOut(){return prefs.getBool("lockout",false);}
bool Storage::security(unsigned n,bool lockout){return prefs.putUInt("failures",n)==4&&prefs.putBool("lockout",lockout)==1;}
String Storage::cached(){Guard g(mutex,__func__);if(!g.ok)return "";String best;unsigned bestVersion=0;for(const char* path:{"/cache-a","/cache-b"}){String s=read(path,MAX_CONFIG_BYTES+80);int nl=s.indexOf('\n');if(nl!=64)continue;String raw=s.substring(nl+1);if(digest(raw)!=s.substring(0,nl))continue;Config c;String e;if(decodeConfig(raw,c,e)&&(best.isEmpty()||c.version>=bestVersion)){best=raw;bestVersion=c.version;}}return best;}
Storage::WriteResult Storage::tryCache(const String& json,unsigned version){
 Guard g(mutex,__func__);if(!g.ok)return WriteResult::BUSY;
 if(!ready)return WriteResult::FAILED;
 if(!atomic(version%2?"/cache-a":"/cache-b",digest(json)+"\n"+json))return WriteResult::FAILED;
 if(prefs.putBool("configured",true)!=1){Serial.println("STORAGE_ERROR: op=tryCache reason=NVS_WRITE_FAILED");return WriteResult::FAILED;}
 return WriteResult::STORED;
}
 bool Storage::cache(const String& json,unsigned version){return tryCache(json,version)==WriteResult::STORED;}
bool Storage::append(const Event& event,bool online){
 #if SMARTLOCK_BOOT_TRACE
 Serial.println("EVENT_TRACE: append entered");
 #endif
 Guard g(mutex,__func__);
 #if SMARTLOCK_BOOT_TRACE
 Serial.printf("EVENT_TRACE: mutex acquired=%d ready=%d\n",g.ok,ready);
 #endif
 if(!g.ok||!ready)return false;
 // Count names once per boot. Arduino openNextFile opens/stats every file;
 // on a large LittleFS queue this delayed setup beyond the task watchdog.
 if(!eventCountKnown){
  #if SMARTLOCK_BOOT_TRACE
  Serial.println("EVENT_TRACE: counting /events names");
  #endif
  DIR* dir=opendir("/littlefs/events");
  if(!dir){Serial.println("EVENT_ERROR: cannot open /events");return false;}
  size_t count=0,scanned=0;int scanError=0;
  for(;;){
   errno=0;struct dirent* entry=readdir(dir);
   if(!entry){scanError=errno;break;}
   String name(entry->d_name);
   if(name!="."&&name!=".."&&!name.endsWith(".tmp"))count++;
   if(++scanned%32==0){
    // Feed only a subscribed caller after measurable scan progress.
    if(esp_task_wdt_status(nullptr)==ESP_OK)esp_task_wdt_reset();
    delay(1);
   }
  }
  closedir(dir);
  if(scanError){Serial.println("EVENT_ERROR: directory scan failed");return false;}
  eventCount=count;eventCountKnown=true;
  #if SMARTLOCK_BOOT_TRACE
  Serial.printf("EVENT_TRACE: directory counted, files=%u\n",unsigned(eventCount));
  #endif
 }
 if(eventCount>=MAX_EVENTS){Serial.println("EVENT_ERROR: event queue full");return false;}
 DynamicJsonDocument d(1536);String id=String(DEVICE_ID)+"-"+String((unsigned long long)bootId)+"-"+String((unsigned long long)++sequence);d["eventId"]=id;d["deviceId"]=DEVICE_ID;if(event.userId.empty())d["userId"]=nullptr;else d["userId"]=event.userId.c_str();int64_t epoch=deviceClock.now();d["timestamp"]=epoch;d["timeQuality"]=epoch?"SYNCED":"UNTRUSTED";d["bootId"]=String((unsigned long long)bootId);d["uptimeMillis"]=monotonicMs();d["method"]=event.method.c_str();d["result"]=event.result.c_str();d["reason"]=event.reason.c_str();d["doorState"]=event.doorOpen?"OPEN":"CLOSED";d["networkState"]=online?"ONLINE":"OFFLINE";String raw;serializeJson(d,raw);Serial.printf("event=%s method=%s result=%s reason=%s\n",id.c_str(),event.method.c_str(),event.result.c_str(),event.reason.c_str());bool saved=atomic("/events/"+id+".json",raw);if(saved)eventCount++;return saved;
}
// Snapshot names without opening every file. Release the application mutex after
// each directory entry; network maintenance must not monopolize event writes.
static std::vector<String> storagePaths(SemaphoreHandle_t mutex,const char* folder){
 std::vector<String> paths;DIR* dir=nullptr;
 {Guard g(mutex,__func__);if(!g.ok)return paths;dir=opendir((String("/littlefs")+folder).c_str());}
 if(!dir)return paths;
 bool failed=false;
 for(;;){
  String name;bool done=false;
  {Guard g(mutex,__func__);if(!g.ok){failed=true;break;}
   errno=0;struct dirent* entry=readdir(dir);
   if(!entry){done=true;failed=errno!=0;}else name=entry->d_name;
  }
  if(done)break;
  if(name!="."&&name!=".."&&!name.endsWith(".tmp"))paths.push_back(String(folder)+"/"+name);
  delay(1); // Outside the lock: allow the control task to append/finish commands.
 }
 {Guard g(mutex,__func__);if(g.ok)closedir(dir);else {closedir(dir);failed=true;}}
 if(failed){Serial.println("STORAGE_SCAN: incomplete; retry next sync");paths.clear();}
 return paths;
}
String Storage::eventBatch(){
 DynamicJsonDocument out(16384);JsonArray events=out.createNestedArray("events");
 for(const String& path:storagePaths(mutex,"/events")){
  if(events.size()>=10)break;
  String raw;
  {Guard g(mutex,__func__);if(!g.ok)return "";raw=read(path,1536);}
  DynamicJsonDocument e(1536);if(deserializeJson(e,raw)){delay(1);continue;}
  int64_t epoch=deviceClock.now();
  if((e["timestamp"]|int64_t(0))==0&&String(e["bootId"]|"")==String((unsigned long long)bootId)&&epoch){
   e["timestamp"]=epoch-(int64_t)(monotonicMs()-e["uptimeMillis"].as<uint64_t>());e["timeQuality"]="RECONSTRUCTED";
   raw="";serializeJson(e,raw);
   {Guard g(mutex,__func__);if(!g.ok)return "";if(!atomic(path,raw))return "";}
  }
  events.add(e.as<JsonObject>());delay(1);
 }
 if(events.size()==0)return "";String raw;serializeJson(out,raw);return raw;
}
bool Storage::acknowledgeEvents(const String& response){
 DynamicJsonDocument d(2048);if(deserializeJson(d,response)||!d["accepted"].is<JsonArray>())return false;
 // Validate the complete response before deleting any acknowledged event.
 for(JsonVariant v:d["accepted"].as<JsonArray>())if(!key(v.as<const char*>()))return false;
 for(JsonVariant v:d["accepted"].as<JsonArray>()){
  {Guard g(mutex,__func__);if(!g.ok)return false;String path=String("/events/")+v.as<const char*>()+".json";
   if(LittleFS.exists(path)){if(!LittleFS.remove(path))return false;if(eventCountKnown&&eventCount)eventCount--;}
  }
  delay(1);
 }
 return true;
}
String Storage::record(const String& id){Guard g(mutex,__func__);return g.ok?read(commandPath(id),4096):"";}
Storage::CommandReservation Storage::reserveCommand(const String& raw){Guard g(mutex,__func__);if(!g.ok)return CommandReservation::BUSY;DynamicJsonDocument d(4096);if(deserializeJson(d,raw)||!key(d["commandId"]|""))return CommandReservation::FAILED;String id=d["commandId"].as<String>();String path=commandPath(id);if(LittleFS.exists(path)){
 DynamicJsonDocument existing(4096);
 if(deserializeJson(existing,read(path,4096))||String(existing["commandId"]|"")!=id){Serial.println("STORAGE_ERROR: op=reserveCommand reason=JOURNAL_ID_MISMATCH");return CommandReservation::FAILED;}
 return CommandReservation::DUPLICATE;
}unsigned count=0;File dir=LittleFS.open("/journal");for(File f=dir.openNextFile();f;f=dir.openNextFile()){String p=f.path();f.close();String t=read(p,4096);DynamicJsonDocument old(4096);if(!deserializeJson(old,t)&&old["acknowledged"]==true&&deviceClock.now()>old["expiresAt"].as<int64_t>()){LittleFS.remove(p);}else if(!p.endsWith(".tmp"))count++;}if(count>=MAX_COMMAND_JOURNAL){Serial.println("STORAGE_ERROR: op=reserveCommand reason=JOURNAL_FULL");return CommandReservation::FAILED;}d["localState"]="STARTED";d["localReason"]="RESET_INTERRUPTED";d["acknowledged"]=false;String t;serializeJson(d,t);return atomic(path,t)?CommandReservation::STORED:CommandReservation::FAILED;}
Storage::WriteResult Storage::tryUpdateCommand(const String& id,const String& state,const String& reason,unsigned slot){Guard g(mutex,__func__);if(!g.ok)return WriteResult::BUSY;DynamicJsonDocument d(4096);if(deserializeJson(d,read(commandPath(id),4096))||String(d["commandId"]|"")!=id)return WriteResult::FAILED;d["localState"]=state;d["localReason"]=reason;if(slot)d["templateId"]=slot;String t;serializeJson(d,t);return atomic(commandPath(id),t)?WriteResult::STORED:WriteResult::FAILED;}
bool Storage::updateCommand(const String& id,const String& state,const String& reason,unsigned slot){return tryUpdateCommand(id,state,reason,slot)==WriteResult::STORED;}
bool Storage::markReservedSlot(const String& id,unsigned slot){return updateCommand(id,"STARTED","RESET_INTERRUPTED_TEMPLATE_QUARANTINED",slot);}
String Storage::completion(){
 for(const String& path:storagePaths(mutex,"/journal")){
  String raw;
  {Guard g(mutex,__func__);if(!g.ok)return "";raw=read(path,4096);}
  DynamicJsonDocument d(4096);
  if(!deserializeJson(d,raw)&&d["acknowledged"]!=true){
   String state=d["localState"]|"";
   if(state=="EXECUTED"||state=="FAILED"){
    DynamicJsonDocument out(1024);out["commandId"]=d["commandId"];out["state"]=state;out["reason"]=d["localReason"];
    if(d.containsKey("templateId"))out["templateId"]=d["templateId"];
    String result;serializeJson(out,result);return result;
   }
  }
  delay(1);
 }
 return "";
}
bool Storage::acknowledgeCommand(const String& id){Guard g(mutex,__func__);if(!g.ok)return false;DynamicJsonDocument d(4096);if(deserializeJson(d,read(commandPath(id),4096))||String(d["commandId"]|"")!=id)return false;d["acknowledged"]=true;String raw;serializeJson(d,raw);return atomic(commandPath(id),raw);}
bool Storage::recoverCommands(){Guard g(mutex,__func__);if(!g.ok)return false;File dir=LittleFS.open("/journal");for(File f=dir.openNextFile();f;f=dir.openNextFile()){String path=f.path();f.close();String raw=read(path,4096);if(path.endsWith(".tmp"))continue;DynamicJsonDocument d(4096);if(deserializeJson(d,raw))return false;if(String(d["localState"]|"")=="STARTED"){d["localState"]="FAILED";raw="";serializeJson(d,raw);if(!atomic(path,raw))return false;}}return true;}

