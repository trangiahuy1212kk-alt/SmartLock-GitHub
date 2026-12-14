#include "Runtime.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_task_wdt.h>
#include <time.h>
QueueHandle_t networkIncoming=nullptr,statusOutgoing=nullptr;
static String token,refresh;static uint64_t tokenUntil=0;
static bool notify(FromNetwork::Kind kind,const String& text=""){
 auto* value=new FromNetwork{kind,text};
 if(kind==FromNetwork::COMMAND){
  // A server-claimed command must survive temporary queue backpressure.
  while(xQueueSend(networkIncoming,&value,pdMS_TO_TICKS(100))!=pdTRUE)esp_task_wdt_reset();
  return true;
 }
 if(xQueueSend(networkIncoming,&value,pdMS_TO_TICKS(100))==pdTRUE)return true;
 delete value;return false;
}
class BoundedBody:public Stream{public:String data;size_t write(uint8_t b)override{if(data.length()>=MAX_CONFIG_BYTES)return 0;data+=(char)b;return 1;}size_t write(const uint8_t* b,size_t n)override{if(data.length()+n>MAX_CONFIG_BYTES)return 0;data.concat((const char*)b,n);return n;}int available()override{return 0;}int read()override{return -1;}int peek()override{return -1;}void flush()override{}};
static String encode(const String& s){String out;for(unsigned char c:s){if(isalnum(c)||c=='-'||c=='_'||c=='.'||c=='~')out+=(char)c;else{char b[4];snprintf(b,sizeof(b),"%%%02X",c);out+=b;}}return out;}
// The TCP destination stays the URL host. Only backend requests may use an
// explicit DNS certificate identity; Google endpoints use their normal hostname.
class BackendTLSClient:public WiFiClientSecure{
 const char* expectedName;
public:
 explicit BackendTLSClient(const char* name):expectedName(name){}
 using WiFiClientSecure::connect;
 int connect(const char* host,uint16_t port)override{
  if(!expectedName||!expectedName[0])return WiFiClientSecure::connect(host,port);
  IPAddress address;if(!WiFi.hostByName(host,address))return 0;
  return WiFiClientSecure::connect(address,port,expectedName,ROOT_CA,nullptr,nullptr);
 }
 int connect(const char* host,uint16_t port,int32_t timeout)override{
  _timeout=timeout;return connect(host,port);
 }
};
static String request(const String& url,const String& data,int& code,bool bearer=true,const String& type="application/json"){
 const char* step=url.indexOf("identitytoolkit.googleapis.com")>=0?"FIREBASE_LOGIN":url.indexOf("securetoken.googleapis.com")>=0?"FIREBASE_REFRESH":url.endsWith("/heartbeat")?"HEARTBEAT":url.endsWith("/config")?"CONFIG":url.endsWith("/events")?"EVENTS":url.endsWith("/claim")?"CLAIM":"COMPLETE";
 bool backendRequest=strlen(BACKEND_URL)&&url.startsWith(String(BACKEND_URL)+"/");
 code=-1;HTTPClient http;BackendTLSClient tls(backendRequest?BACKEND_TLS_NAME:"");WiFiClient lan;
 if(url.startsWith("https://")){if(!strlen(ROOT_CA)){Serial.println("NET_ERROR: CA_MISSING");return "";}tls.setCACert(ROOT_CA);tls.setTimeout(HTTP_TIMEOUT_MS);tls.setHandshakeTimeout(5);if(!http.begin(tls,url))return "";}
 else if(ALLOW_LAN_HTTP&&url.startsWith("http://")){if(!http.begin(lan,url))return "";}else return "";
 http.setTimeout(HTTP_TIMEOUT_MS);http.setConnectTimeout(HTTP_TIMEOUT_MS);if(bearer)http.addHeader("Authorization","Bearer "+token);http.addHeader("Content-Type",type);
 code=data.isEmpty()?http.GET():http.POST(data);String response;
 if(code>0&&http.getSize()<=int(MAX_CONFIG_BYTES)){BoundedBody output;if(http.writeToStream(&output)>=0)response=std::move(output.data);else code=-2;}
 if(code<0){char detail[160]={0};int tlsError=tls.lastError(detail,sizeof(detail));Serial.printf("NET_ERROR: step=%s http=%d tls=%d detail=%s heap=%u largest=%u\n",step,code,tlsError,detail,ESP.getFreeHeap(),ESP.getMaxAllocHeap());}
 else if(code>=400)Serial.printf("NET_ERROR: step=%s HTTP=%d\n",step,code);
 http.end();if(code==401){token="";tokenUntil=0;}return response;
}
static bool authenticate(){
 if(!token.isEmpty()&&monotonicMs()<tokenUntil)return true;String body;bool renew=!refresh.isEmpty();
 if(renew)body="grant_type=refresh_token&refresh_token="+encode(refresh);
 else {DynamicJsonDocument d(1024);d["email"]=DEVICE_EMAIL;d["password"]=DEVICE_PASSWORD;d["returnSecureToken"]=true;serializeJson(d,body);}
 int code;String url=renew?"https://securetoken.googleapis.com/v1/token?key=":"https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=";String response=request(url+FIREBASE_API_KEY,body,code,false,renew?"application/x-www-form-urlencoded":"application/json");body="";
 DynamicJsonDocument d(8192);DeserializationError parseError=deserializeJson(d,response);if(code!=200||parseError){
  // Only print a recognized Firebase error label, never the response/token.
  const char* reason=d["error"]["message"]|"AUTH_RESPONSE_INVALID";
  const char* safe="AUTH_FAILED";
  for(const char* known:{"INVALID_LOGIN_CREDENTIALS","INVALID_PASSWORD","EMAIL_NOT_FOUND","USER_DISABLED","API_KEY_INVALID","TOO_MANY_ATTEMPTS_TRY_LATER","AUTH_RESPONSE_INVALID"})if(strcmp(reason,known)==0)safe=known;
  Serial.printf("NET_AUTH: failed HTTP=%d reason=%s\n",code,safe);token="";refresh="";return false;
 }
 token=d[renew?"id_token":"idToken"].as<String>();refresh=d[renew?"refresh_token":"refreshToken"].as<String>();unsigned lifetime=String(d[renew?"expires_in":"expiresIn"]|"3600").toInt();tokenUntil=monotonicMs()+uint64_t(lifetime>60?lifetime-60:1)*1000;Serial.printf("NET_AUTH: %s\n",token.isEmpty()?"TOKEN_MISSING":"OK");return !token.isEmpty();
}
static void run(void*){
 esp_task_wdt_add(nullptr);
 #if SMARTLOCK_CLOUD_ENABLED
 Serial.printf("NET_START: backend=%s tlsName=%s heap=%u largest=%u\n",BACKEND_URL,strlen(BACKEND_TLS_NAME)?BACKEND_TLS_NAME:"URL_HOST",ESP.getFreeHeap(),ESP.getMaxAllocHeap());
 if(!strlen(WIFI_SSID)||!strlen(DEVICE_PASSWORD)||!strlen(DEVICE_EMAIL)||!strlen(FIREBASE_API_KEY)||!strlen(BACKEND_URL)||!strlen(ROOT_CA)){Serial.println("NET_ERROR: CLOUD_CONFIG_INCOMPLETE");notify(FromNetwork::OFFLINE,"CLOUD_CONFIG_INCOMPLETE");esp_task_wdt_delete(nullptr);vTaskDelete(nullptr);return;}
 WiFi.mode(WIFI_STA);WiFi.begin(WIFI_SSID,WIFI_PASSWORD);configTime(0,0,"pool.ntp.org","time.google.com");
 uint64_t reconnectAt=0,authRetry=0,hbAt=0,cfgAt=0,claimAt=0,eventAt=0,ackAt=0;unsigned heartbeatFailures=0;constexpr unsigned HEARTBEAT_FAILURES_BEFORE_OFFLINE=3;bool reachable=false,wifiReported=false,timeReported=false;int64_t recoveryBefore=0;uint64_t recoveryAt=0;bool recoveryDone=false;
 for(;;){esp_task_wdt_reset();uint64_t t=monotonicMs();if(WiFi.status()!=WL_CONNECTED){wifiReported=false;if(reachable){notify(FromNetwork::OFFLINE,"NETWORK_LOST");reachable=false;}if(t>=reconnectAt){Serial.printf("NET_WIFI: waiting status=%d\n",int(WiFi.status()));WiFi.reconnect();reconnectAt=t+15000;}vTaskDelay(pdMS_TO_TICKS(100));continue;}
 if(!wifiReported){Serial.printf("NET_WIFI: connected IP=%s RSSI=%d\n",WiFi.localIP().toString().c_str(),WiFi.RSSI());wifiReported=true;}
 time_t systemNow=time(nullptr);if(!deviceClock.now()&&systemNow>1700000000)deviceClock.set(int64_t(systemNow)*1000);
 if(!deviceClock.now()){if(t>=reconnectAt){Serial.println("NET_TIME: waiting for NTP");reconnectAt=t+15000;}vTaskDelay(pdMS_TO_TICKS(100));continue;}
 if(!timeReported){Serial.println("NET_TIME: OK; authenticating device");timeReported=true;recoveryBefore=deviceClock.now();}
 if(t<authRetry){vTaskDelay(pdMS_TO_TICKS(100));continue;}if(!authenticate()){esp_task_wdt_reset();authRetry=t+10000;if(reachable){reachable=false;notify(FromNetwork::OFFLINE,"DEVICE_AUTH_FAILED");}continue;}
 esp_task_wdt_reset();
 DeviceStatus status;if(xQueuePeek(statusOutgoing,&status,0)!=pdTRUE||!status.doorKnown){vTaskDelay(pdMS_TO_TICKS(30));continue;}int code=0;String response;
 if(t>=hbAt){DynamicJsonDocument d(512);d["doorState"]=status.doorOpen?"OPEN":"CLOSED";d["lockOutputState"]=status.unlocked?"ON":"OFF";d["doorHeldOpenSeconds"]=10;d["lockFeedbackAvailable"]=false;d["lockState"]=status.unlocked?"UNLOCKED":"LOCKED";d["systemState"]=status.state;d["appliedVersion"]=status.version;String body;serializeJson(d,body);response=request(String(BACKEND_URL)+"/api/device/heartbeat",body,code);DynamicJsonDocument heartbeat(512);bool ok=code==200&&!deserializeJson(heartbeat,response)&&heartbeat["ok"]==true;hbAt=monotonicMs()+(ok?5000:1000);if(ok){heartbeatFailures=0;if(!reachable)Serial.println("NET_BACKEND: ONLINE");notify(FromNetwork::ONLINE,"NETWORK_RECOVERED");reachable=true;}else{if(heartbeatFailures<HEARTBEAT_FAILURES_BEFORE_OFFLINE)heartbeatFailures++;Serial.printf("NET_BACKEND: heartbeat failed HTTP=%d consecutive=%u/%u\n",code,heartbeatFailures,HEARTBEAT_FAILURES_BEFORE_OFFLINE);if(reachable&&heartbeatFailures>=HEARTBEAT_FAILURES_BEFORE_OFFLINE){notify(FromNetwork::OFFLINE,"BACKEND_UNAVAILABLE");reachable=false;}}}
 else if(reachable&&t>=cfgAt){response=request(String(BACKEND_URL)+"/api/device/config","",code);cfgAt=monotonicMs()+10000;if(code==200)notify(FromNetwork::CONFIG,response);}
 else if(reachable&&t>=ackAt){String ack=storage.completion();ackAt=t+1000;if(!ack.isEmpty()){response=request(String(BACKEND_URL)+"/api/device/complete",ack,code);DynamicJsonDocument d(1024);if(code==200&&!deserializeJson(d,ack))storage.acknowledgeCommand(d["commandId"].as<String>());}}
 else if(reachable&&!recoveryDone&&t>=recoveryAt){
  recoveryAt=t+10000;DynamicJsonDocument bodyDoc(256);bodyDoc["before"]=recoveryBefore;String body;serializeJson(bodyDoc,body);
  response=request(String(BACKEND_URL)+"/api/device/recover",body,code);DynamicJsonDocument oldCommands(16384);
  if(code==200&&!deserializeJson(oldCommands,response)&&oldCommands["commands"].is<JsonArray>()){
   JsonArray commands=oldCommands["commands"].as<JsonArray>();recoveryDone=commands.size()==0;
   for(JsonObject old:commands){String raw;serializeJson(old,raw);notify(FromNetwork::COMMAND,raw);}
  }else if(code==404){recoveryDone=true;Serial.println("NET_RECOVERY: backend update required for old commands");}
 }
 else if(reachable&&t>=claimAt){claimAt=t+2000;DynamicJsonDocument d(256);d["systemState"]=status.state;String body;serializeJson(d,body);response=request(String(BACKEND_URL)+"/api/device/claim",body,code);DynamicJsonDocument command(4096);if(code==200&&!deserializeJson(command,response)&&command["command"].is<JsonObject>()){String raw;serializeJson(command["command"],raw);notify(FromNetwork::COMMAND,raw);}}
 else if(reachable&&t>=eventAt){eventAt=t+3000;String body=storage.eventBatch();if(!body.isEmpty()){response=request(String(BACKEND_URL)+"/api/device/events",body,code);if(code==200)storage.acknowledgeEvents(response);}}
 vTaskDelay(pdMS_TO_TICKS(30));
 }
 #else
 notify(FromNetwork::OFFLINE,"CLOUD_DISABLED");esp_task_wdt_delete(nullptr);vTaskDelete(nullptr);
 #endif
}
void networkBegin(){networkIncoming=xQueueCreate(4,sizeof(FromNetwork*));statusOutgoing=xQueueCreate(1,sizeof(DeviceStatus));if(networkIncoming&&statusOutgoing&&xTaskCreatePinnedToCore(run,"backend",12288,nullptr,1,nullptr,0)!=pdPASS){vQueueDelete(networkIncoming);vQueueDelete(statusOutgoing);networkIncoming=nullptr;statusOutgoing=nullptr;}}
