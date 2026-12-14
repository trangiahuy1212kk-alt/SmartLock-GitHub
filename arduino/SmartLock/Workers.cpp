#include "Runtime.h"
#include <Adafruit_Fingerprint.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <esp_task_wdt.h>
QueueHandle_t workerJobs=nullptr,workerResults=nullptr;bool fingerprintReady=false;std::atomic<bool> maintenanceAllowed{false};
static HardwareSerial uart(2);static Adafruit_Fingerprint finger(&uart);
static void result(WorkerResult* r){
 if(r->kind==WorkerResult::JOB_RESULT||r->kind==WorkerResult::PIN_RESULT){
  while(xQueueSend(workerResults,&r,pdMS_TO_TICKS(100))!=pdTRUE)esp_task_wdt_reset();
 }else if(xQueueSend(workerResults,&r,pdMS_TO_TICKS(100))!=pdTRUE)delete r;
}
static uint8_t nibble(char c){return c>='0'&&c<='9'?c-'0':tolower(c)-'a'+10;}
static bool verify(WorkerJob& job,bool& systemError){
 uint8_t salt[64],expected[32]{},u[32]{},acc[32]{},data[68]{};size_t count=job.credential.saltHex.size()/2;
 for(size_t i=0;i<count;i++)salt[i]=(nibble(job.credential.saltHex[i*2])<<4)|nibble(job.credential.saltHex[i*2+1]);
 for(unsigned i=0;i<32;i++)expected[i]=(nibble(job.credential.hashHex[i*2])<<4)|nibble(job.credential.hashHex[i*2+1]);
 memcpy(data,salt,count);data[count]=0;data[count+1]=0;data[count+2]=0;data[count+3]=1;
 mbedtls_md_context_t ctx;mbedtls_md_init(&ctx);const auto* info=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
 bool ok=info&&mbedtls_md_setup(&ctx,info,1)==0&&mbedtls_md_hmac_starts(&ctx,(const uint8_t*)job.pin,strlen(job.pin))==0;
 auto hmac=[&](const uint8_t* in,size_t len,uint8_t* out){return mbedtls_md_hmac_reset(&ctx)==0&&mbedtls_md_hmac_update(&ctx,in,len)==0&&mbedtls_md_hmac_finish(&ctx,out)==0;};
 if(ok)ok=hmac(data,count+4,u);memcpy(acc,u,32);
 for(unsigned i=1;ok&&i<job.credential.iterations;i++){uint8_t next[32];ok=hmac(u,32,next);memcpy(u,next,32);for(unsigned k=0;k<32;k++)acc[k]^=u[k];if(i%128==0){esp_task_wdt_reset();vTaskDelay(1);}}
 unsigned difference=0;for(unsigned i=0;i<32;i++)difference|=acc[i]^expected[i];mbedtls_md_free(&ctx);mbedtls_platform_zeroize(job.pin,sizeof(job.pin));mbedtls_platform_zeroize(u,sizeof(u));mbedtls_platform_zeroize(acc,sizeof(acc));mbedtls_platform_zeroize(salt,sizeof(salt));mbedtls_platform_zeroize(data,sizeof(data));systemError=!ok;return ok&&!difference;
}
// AS608 index command 0x1F: occupancy is the source of truth, not a
// successful write/delete ACK alone. This device uses the first 162 slots.
static bool readTemplateIndex(uint8_t* index){
 uint8_t bytes[]={0x1F,0};Adafruit_Fingerprint_Packet p(FINGERPRINT_COMMANDPACKET,sizeof(bytes),bytes);finger.writeStructuredPacket(p);
 if(finger.getStructuredPacket(&p,1000)!=FINGERPRINT_OK||p.type!=FINGERPRINT_ACKPACKET||p.length<35||p.data[0]!=FINGERPRINT_OK)return false;
 memcpy(index,p.data+1,32);return true;
}
static bool slotOccupied(const uint8_t* index,unsigned slot){return slot<256&&(index[slot/8]&(1u<<(slot%8)));}
static unsigned freeSlot(const std::vector<unsigned>& reserved){
 uint8_t index[32];if(!readTemplateIndex(index))return 0;
 for(unsigned slot=1;slot<std::min<unsigned>(finger.capacity,163);slot++)if(!slotOccupied(index,slot)&&std::find(reserved.begin(),reserved.end(),slot)==reserved.end())return slot;
 return 0;
}
// SEARCH command uses char buffer 1 and an explicit [slot, slot+1) range.
// Searching linked slots first prevents a legacy orphan from shadowing a valid
// credential. Main controller still validates state/user/schedule/PIN policy.
static uint8_t searchLinkedSlots(const std::vector<unsigned>& slots){
 for(unsigned slot:slots){
  if(slot<1||slot>162)continue;
  uint8_t bytes[]={FINGERPRINT_SEARCH,1,uint8_t(slot>>8),uint8_t(slot),0,1};
  Adafruit_Fingerprint_Packet p(FINGERPRINT_COMMANDPACKET,sizeof(bytes),bytes);finger.writeStructuredPacket(p);
  if(finger.getStructuredPacket(&p,1000)!=FINGERPRINT_OK||p.type!=FINGERPRINT_ACKPACKET||p.length<3)return FINGERPRINT_PACKETRECIEVEERR;
  uint8_t status=p.data[0];
  if(status==FINGERPRINT_OK){
   if(p.length<7)return FINGERPRINT_PACKETRECIEVEERR;
   unsigned found=(unsigned(p.data[1])<<8)|p.data[2];
   if(found!=slot)return FINGERPRINT_PACKETRECIEVEERR;
   finger.fingerID=found;finger.confidence=(unsigned(p.data[3])<<8)|p.data[4];
   Serial.printf("FP_SEARCH: mode=LINKED slot=%u status=MATCH confidence=%u\n",found,finger.confidence);return FINGERPRINT_OK;
  }
  Serial.printf("FP_SEARCH: mode=LINKED slot=%u status=0x%02X\n",slot,status);
  if(status!=FINGERPRINT_NOTFOUND)return status;
  esp_task_wdt_reset();vTaskDelay(1);
 }
 return FINGERPRINT_NOTFOUND;
}
static bool waitImage(uint64_t deadline,bool remove){while(monotonicMs()<deadline&&maintenanceAllowed.load()){esp_task_wdt_reset();uint8_t r=finger.getImage();if(remove?r==FINGERPRINT_NOFINGER:r==FINGERPRINT_OK)return true;if(r==FINGERPRINT_PACKETRECIEVEERR||r==FINGERPRINT_TIMEOUT)return false;vTaskDelay(pdMS_TO_TICKS(100));}return false;}
static WorkerResult* execute(WorkerJob& job,bool ready){
 auto* r=new WorkerResult{};r->token=job.token;r->id=job.kind==WorkerJob::PIN?job.credential.id.c_str():job.commandId;
 if(job.kind==WorkerJob::PIN){r->kind=WorkerResult::PIN_RESULT;bool cryptoError=false;r->ok=verify(job,cryptoError);r->reason=cryptoError?"CRYPTO_ERROR":r->ok?"PIN_OK":"INVALID_PIN";return r;}
 r->kind=WorkerResult::JOB_RESULT;r->reason="FINGERPRINT_NOT_READY";if(!ready)return r;
 if(job.kind==WorkerJob::DELETE_TEMPLATE){
  r->slot=job.slot;uint8_t index[32];
  if(!readTemplateIndex(index)){r->reason="TEMPLATE_DELETE_VERIFY_FAILED";return r;}
  // Already empty is also a successful, verified deletion (safe retry).
  if(slotOccupied(index,job.slot)&&finger.deleteModel(job.slot)!=FINGERPRINT_OK){r->reason="TEMPLATE_DELETE_FAILED";return r;}
  r->ok=readTemplateIndex(index)&&!slotOccupied(index,job.slot);
  r->reason=r->ok?"TEMPLATE_DELETED":"TEMPLATE_DELETE_VERIFY_FAILED";return r;
 }
 // Search sample 1 before allocating/storing a slot, including revoked and
 // orphan sensor templates. Never create a second copy of the same finger.
 if(!waitImage(job.deadline,false)||finger.image2Tz(1)!=FINGERPRINT_OK){r->reason="ENROLL_FIRST_SAMPLE_FAILED";return r;}
 uint8_t search=finger.fingerFastSearch();
 if(search==FINGERPRINT_OK){
  r->slot=finger.fingerID;
  bool linked=std::find(job.occupiedSlots.begin(),job.occupiedSlots.end(),r->slot)!=job.occupiedSlots.end();
  r->reason=linked?"FINGERPRINT_ALREADY_REGISTERED":"FINGERPRINT_ORPHAN_EXISTS";return r;
 }
 if(search!=FINGERPRINT_NOTFOUND){r->reason="FINGERPRINT_SEARCH_FAILED";return r;}
 r->slot=freeSlot(job.occupiedSlots);if(!r->slot){r->reason="NO_FREE_SLOT_OR_INDEX_UNSUPPORTED";return r;}
 if(!storage.markReservedSlot(job.commandId,r->slot)){r->reason="JOURNAL_WRITE_FAILED";return r;}
 // Both samples are from the same command and have one absolute deadline.
 result(new WorkerResult{WorkerResult::JOB_RESULT,job.commandId,"REMOVE_FINGER",job.token,false,0});
 if(!waitImage(job.deadline,true)||!waitImage(job.deadline,false)||finger.image2Tz(2)!=FINGERPRINT_OK){r->reason="ENROLL_SECOND_SAMPLE_FAILED";return r;}
 if(finger.createModel()!=FINGERPRINT_OK){r->reason="ENROLL_SAMPLE_MISMATCH";return r;}
 if(monotonicMs()>=job.deadline||!maintenanceAllowed.load()){r->reason="ENROLL_TIMEOUT";return r;}
 r->ok=finger.storeModel(r->slot)==FINGERPRINT_OK;r->reason=r->ok?"TEMPLATE_ENROLLED":"TEMPLATE_STORE_FAILED";return r;
}
static void work(void*){
 esp_task_wdt_add(nullptr);bool ready=false,seen=false;uint64_t retry=0;std::vector<unsigned> linkedSlots;
 Serial.println("FP_MATCH_MODE: LINKED_FIRST_V1");
 #if SMARTLOCK_FINGERPRINT_ENABLED
 uart.begin(57600,SERIAL_8N1,FP_RX,FP_TX);finger.begin(57600);
 #endif
 for(;;){esp_task_wdt_reset();
 #if SMARTLOCK_FINGERPRINT_ENABLED
 if(!ready&&monotonicMs()>=retry){retry=monotonicMs()+30000;ready=finger.verifyPassword()&&finger.getParameters()==FINGERPRINT_OK;result(new WorkerResult{ready?WorkerResult::SENSOR_READY:WorkerResult::SENSOR_FAILED,"",ready?"AS608_READY":"AS608_UNAVAILABLE",0,ready,0});}
 #endif
 WorkerJob* job=nullptr;if(xQueueReceive(workerJobs,&job,pdMS_TO_TICKS(20))==pdTRUE){
 if(job->kind==WorkerJob::SYNC_FINGER_SLOTS){linkedSlots=std::move(job->occupiedSlots);Serial.printf("FP_LINKED_SLOTS: version=%u count=%u slots=",job->token,unsigned(linkedSlots.size()));for(unsigned slot:linkedSlots)Serial.printf(" %u",slot);Serial.println();delete job;continue;}
 auto* r=execute(*job,ready);delete job;result(r);seen=true;continue;
}
 #if SMARTLOCK_FINGERPRINT_ENABLED
 if(ready){uint8_t status=finger.getImage();if(status==FINGERPRINT_NOFINGER)seen=false;else if(status==FINGERPRINT_OK&&!seen){seen=true;uint8_t convert=finger.image2Tz(1),search=convert;
 if(convert==FINGERPRINT_OK){
  search=searchLinkedSlots(linkedSlots);
  // Only fall back when there was genuinely no linked match, not a UART error.
  if(search==FINGERPRINT_NOTFOUND){search=finger.fingerFastSearch();Serial.printf("FP_SEARCH: mode=ALL status=0x%02X slot=%u confidence=%u\n",search,search==FINGERPRINT_OK?finger.fingerID:0,search==FINGERPRINT_OK?finger.confidence:0);}
 }if(convert!=FINGERPRINT_OK)Serial.printf("FP_IMAGE: convert_status=0x%02X\n",convert);else if(search!=FINGERPRINT_OK&&search!=FINGERPRINT_NOTFOUND)Serial.printf("FP_SEARCH_ERROR: status=0x%02X\n",search);if(search==FINGERPRINT_OK)result(new WorkerResult{WorkerResult::FINGER_FOUND,"","",0,true,finger.fingerID,finger.confidence});else if(search==FINGERPRINT_NOTFOUND)result(new WorkerResult{WorkerResult::FINGER_UNKNOWN,"","UNKNOWN_FINGERPRINT",0,false,0});}else if(status==FINGERPRINT_TIMEOUT||status==FINGERPRINT_PACKETRECIEVEERR){ready=false;retry=monotonicMs()+5000;result(new WorkerResult{WorkerResult::SENSOR_FAILED,"","AS608_DISCONNECTED",0,false,0});}}
 #endif
 vTaskDelay(pdMS_TO_TICKS(60));
 }
}
void workerBegin(){workerJobs=xQueueCreate(2,sizeof(WorkerJob*));workerResults=xQueueCreate(8,sizeof(WorkerResult*));if(workerJobs&&workerResults&&xTaskCreatePinnedToCore(work,"crypto-as608",8192,nullptr,1,nullptr,0)!=pdPASS){vQueueDelete(workerJobs);vQueueDelete(workerResults);workerJobs=nullptr;workerResults=nullptr;}}
