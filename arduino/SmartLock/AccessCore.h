#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include <algorithm>
namespace smartlock {
enum class State {LOCKED,AUTHENTICATING,AUTHORIZED,UNLOCKED,DOOR_OPEN,DOOR_CLOSED,RELOCK,AUTH_FAILED,LOCKOUT,ALARM};
inline const char* stateName(State s){static const char* names[]={"LOCKED","AUTHENTICATING","AUTHORIZED","UNLOCKED","DOOR_OPEN","DOOR_CLOSED","RELOCK","AUTH_FAILED","LOCKOUT","ALARM"};return names[(unsigned)s];}
inline constexpr uint32_t DOOR_HELD_OPEN_MS=10000,DOOR_ALARM_MS=3000;
struct Settings{uint32_t authMs=20000,unlockMs=5000,lockoutMs=30000,doorMs=DOOR_HELD_OPEN_MS;unsigned maxFailures=3;
 // 0 preserves the previous wait window: use unlockMs. Optional independent setting.
 uint32_t waitOpenMs=0;
};
struct User{std::string id,name,role,policy,pair;bool enabled=false;int64_t from=0,until=0;unsigned mask=0,start=0,end=0;};
struct Credential{std::string id,userId,type,state,uid,deviceId,saltHex,hashHex;unsigned templateId=0,iterations=0;int64_t from=0,until=0;};
struct Config{bool demo=false;unsigned version=0;Settings settings;std::vector<User> users;std::vector<Credential> credentials;};
struct Event{std::string userId,method,result,reason;bool doorOpen=false;};
struct Hooks{std::function<bool(const Event&)> emit;std::function<bool(bool)> lock;std::function<void(bool)> buzzer;std::function<bool(unsigned,bool)> persistSecurity;std::function<int64_t()> wallTime;std::function<uint64_t()> monotonic;};
class Controller{
public:
 Config config;State state=State::LOCKED;std::string hint="READY",sessionUser,firstCredential,firstMethod;
 bool doorOpen=false,unlocked=false,online=false,fault=false,session=false,opened=false,heldReported=false,forced=false;
 bool doorKnown=false,lockoutActive=false;
 bool pinChecking=false;uint64_t pinCheckAt=0;static constexpr uint32_t pinCheckTimeoutMs=60000;
 uint32_t activePulseMs=0,activeWaitMs=0;
 unsigned failures=0;uint64_t sessionAt=0,unlockAt=0,doorAt=0,buzzAt=0,lockoutAt=0;bool heldBuzz=false;
 explicit Controller(Hooks callbacks):h(std::move(callbacks)){}
 const User* user(const std::string& id)const{for(const auto& u:config.users)if(u.id==id)return &u;return nullptr;}
 const Credential* credential(const std::string& id)const{for(const auto& c:config.credentials)if(c.id==id)return &c;return nullptr;}
 const Credential* byUid(const std::string& uid)const{for(const auto& c:config.credentials)if(c.type=="RFID"&&c.uid==uid)return &c;return nullptr;}
 const Credential* fingerprint(unsigned slot,const std::string& device)const{for(const auto& c:config.credentials)if(c.type=="FINGERPRINT"&&c.templateId==slot&&c.deviceId==device)return &c;return nullptr;}
 const Credential* pin(const std::string& id)const{for(const auto& c:config.credentials)if(c.type=="PIN"&&c.userId==id&&c.state=="ACTIVE")return &c;return nullptr;}
 unsigned remainingAuth(uint64_t t)const{return !pinChecking&&state==State::AUTHENTICATING&&t-sessionAt<config.settings.authMs?(config.settings.authMs-(t-sessionAt)+999)/1000:0;}
 unsigned remainingLockout(uint64_t t)const{return lockoutActive&&t-lockoutAt<config.settings.lockoutMs?(config.settings.lockoutMs-(t-lockoutAt)+999)/1000:0;}
 bool available()const{return doorKnown&&!fault&&!doorOpen&&!session&&!lockoutActive&&!forced;}
 unsigned remainingDoor(uint64_t t)const{return session&&opened&&doorOpen&&!heldReported&&t-doorAt<DOOR_HELD_OPEN_MS?(DOOR_HELD_OPEN_MS-(t-doorAt)+999)/1000:0;}
 unsigned remainingDoorAlarm(uint64_t t)const{return heldBuzz&&t-buzzAt<DOOR_ALARM_MS?(DOOR_ALARM_MS-(t-buzzAt)+999)/1000:0;}
 bool event(std::string method,std::string result,std::string reason,std::string uid=""){
  if(h.emit({uid,method,result,reason,doorOpen}))return true;
  storageFault();return false;
 }
 void boot(bool open,unsigned savedFailures,bool wasLockout,uint64_t t,bool sensorKnown=true){
  config.settings.doorMs=DOOR_HELD_OPEN_MS;
  doorKnown=sensorKnown;doorOpen=open;failures=savedFailures;
  fault=false;session=false;opened=false;heldReported=false;heldBuzz=false;forced=false;
  pinChecking=false;firstCredential.clear();firstMethod.clear();sessionUser.clear();
  unlocked=false;h.lock(false);h.buzzer(false);
  lockoutActive=wasLockout||failures>=config.settings.maxFailures;lockoutAt=t;
  state=lockoutActive?State::LOCKOUT:State::LOCKED;
  hint=doorKnown?"READY":"DOOR_CHECKING";
  // Wait for physical debounce before publishing a door state or allowing access.
  if(doorKnown)recordBootDoor(t);
 }
 void initialDoor(bool open,uint64_t t){
  if(doorKnown)return;
  doorKnown=true;doorOpen=open;if(fault)return;recordBootDoor(t);
 }
 void apply(Config next,uint64_t t){
  if(state==State::AUTHENTICATING)cancel("CONFIG_CHANGED");
  next.settings.doorMs=DOOR_HELD_OPEN_MS;config=std::move(next);
  if(!fault&&!lockoutActive&&failures>=config.settings.maxFailures){
   lockoutActive=true;lockoutAt=t;save(true);
  }
  if(!session&&!fault&&!forced)state=lockoutActive?State::LOCKOUT:State::LOCKED;
 }
 bool beginPin(const std::string& id,uint64_t t){
  if(!available())return false;
  const auto* u=user(id);if(!u){deny("UNKNOWN_USER","PIN",true,t);return false;}
  if(!sessionUser.empty()&&sessionUser!=id){deny("FACTOR_USER_MISMATCH","PIN",true,t);return false;}
  if(u->policy=="TWO_FACTOR"&&firstCredential.empty()){hint=u->pair=="RFID_PIN"?"NEED_RFID_FIRST":"NEED_FINGERPRINT_FIRST";return false;}
  std::string reason;if(!authorized(*u,reason)){deny(reason,"PIN",false,t);return false;}
  if(!pin(id)){deny("NO_ACTIVE_PIN","PIN",false,t);return false;}
  if(state!=State::AUTHENTICATING){sessionAt=t;sessionUser=id;state=State::AUTHENTICATING;}hint="ENTER_PIN";return true;
 }
 bool submitPin(uint64_t t){
  if(state!=State::AUTHENTICATING||pinChecking||!available())return false;
  if(t-sessionAt>=config.settings.authMs){deny("AUTH_TIMEOUT","PIN",false,t);return false;}
  pinChecking=true;pinCheckAt=t;hint="VERIFYING_PIN";return true;
 }
 bool accept(const std::string& cid,const std::string& method,uint64_t t){
  if(!available())return false;
  if(state==State::AUTHENTICATING&&!pinChecking&&t-sessionAt>=config.settings.authMs){deny("AUTH_TIMEOUT",method,false,t);return false;}
  if(pinChecking&&method!="PIN")return false;
  if(pinChecking&&t-pinCheckAt>=pinCheckTimeoutMs){cancel("PIN_CHECK_TIMEOUT");return false;}
  const auto* c=credential(cid);if(!c){deny("UNKNOWN_CREDENTIAL",method,true,t);return false;}
  const auto* u=user(c->userId);std::string reason;if(!u){deny("UNKNOWN_USER",method,false,t);return false;}
  if(!valid(*c,reason)||!authorized(*u,reason)){deny(reason,method,false,t);return false;}
  if(!sessionUser.empty()&&sessionUser!=u->id){deny("FACTOR_USER_MISMATCH",method,true,t);return false;}
  if(u->policy=="SINGLE_FACTOR")return grant(*u,method,t);
  const std::string primary=u->pair=="RFID_PIN"?"RFID":"FINGERPRINT";
  if(firstCredential.empty()){
   if(method!=primary){hint="NEED_PRIMARY_FACTOR";return false;}
   firstCredential=c->id;firstMethod=method;sessionUser=u->id;sessionAt=t;state=State::AUTHENTICATING;hint="WAIT_PIN";return true;
  }
  if(method==firstMethod&&cid==firstCredential){hint="WAIT_PIN";return true;}
  if(method!="PIN"){deny("FACTOR_PAIR_MISMATCH",method,true,t);return false;}
  const auto* first=credential(firstCredential);
  if(!first||first->userId!=u->id||!valid(*first,reason)){deny(first?reason:"CREDENTIAL_REMOVED",method,false,t);return false;}
  return grant(*u,firstMethod+"+PIN",t);
 }
 void wrong(const std::string& reason,const std::string& method,uint64_t t){if(available())deny(reason,method,true,t);}
 void cancel(const std::string& reason="AUTH_CANCELLED"){
  if(state==State::AUTHENTICATING)event("SYSTEM","INFO",reason,sessionUser);
  clearAuth();if(fault)return;
  if(!session&&!forced){state=lockoutActive?State::LOCKOUT:State::LOCKED;hint=doorKnown?"READY":"DOOR_CHECKING";}
 }
 bool remote(uint64_t t){if(!online||!available()||state!=State::LOCKED){hint="REMOTE_STATE_DENIED";return false;}User remoteUser;return grant(remoteUser,"REMOTE",t);}
 void door(bool open,uint64_t t){
  if(!doorKnown){initialDoor(open,t);return;}
  if(open==doorOpen)return;
  // A delayed loop must not accept an opening after the unused session expired.
  if(open&&session&&!opened&&t-unlockAt>=activeWaitMs)relock("UNLOCK_UNUSED");
  doorOpen=open;
  // Closing the physical door always removes that door's alarm, even in fault.
  if(!open){h.lock(false);unlocked=false;heldBuzz=false;forced=false;heldReported=false;h.buzzer(fault);}
  if(!event("SYSTEM","INFO",open?"DOOR_OPEN":"DOOR_CLOSED",sessionUser))return;
  if(fault)return;
  if(open){
   if(session){
    // If the initial relay pulse expired while the valid session was still waiting for the door, re-energize it and hold until closure.
    if(!unlocked){if(!h.lock(true)){systemFault("LOCK_DRIVER_NOT_READY");return;}unlocked=true;}
    opened=true;doorAt=t;heldReported=false;state=State::DOOR_OPEN;hint="DOOR_OPEN";
   }else forceOpen(t);
  }else{
   if(session){state=State::DOOR_CLOSED;relock("DOOR_CLOSED_RELOCK");}
   else{state=lockoutActive?State::LOCKOUT:State::LOCKED;hint=lockoutActive?"LOCKOUT":"READY";}
  }
 }
 // Called after the hardware timer has cut the physical output independently.
 void pulseExpired(uint64_t t){
  h.lock(false);unlocked=false;
  if(session&&!opened&&t-unlockAt>=activeWaitMs)relock("UNLOCK_UNUSED");
 }
 void tick(uint64_t t){
  if(fault)return;
  if(pinChecking&&t-pinCheckAt>=pinCheckTimeoutMs)cancel("PIN_CHECK_TIMEOUT");
  if(state==State::AUTHENTICATING&&!pinChecking&&t-sessionAt>=config.settings.authMs)deny("AUTH_TIMEOUT",firstMethod.empty()?"PIN":firstMethod+"+PIN",false,t);
  if(fault)return;
  // Lockout is independent of the door/alarm enum and cannot be erased by closing.
  if(lockoutActive&&t-lockoutAt>=config.settings.lockoutMs){
   failures=0;save(false);if(fault)return;lockoutActive=false;
   if(!forced){state=State::LOCKED;hint=doorKnown?"READY":"DOOR_CHECKING";}
   if(!event("SYSTEM","INFO","LOCKOUT_ENDED"))return;
  }
  if(unlocked&&!opened&&t-unlockAt>=activePulseMs)pulseExpired(t);
  if(fault)return;
  if(session&&!opened&&t-unlockAt>=activeWaitMs)relock("UNLOCK_UNUSED");
  if(fault)return;
  if(session&&opened&&doorOpen&&!heldReported&&t-doorAt>=DOOR_HELD_OPEN_MS){
   heldReported=true;heldBuzz=true;buzzAt=t;state=State::ALARM;hint="DOOR_HELD_OPEN";
   h.buzzer(true);if(!event("SYSTEM","ALARM","DOOR_HELD_OPEN",sessionUser))return;
  }
  if(heldBuzz&&t-buzzAt>=DOOR_ALARM_MS){heldBuzz=false;h.buzzer(false);}
 }
 void storageFault(){systemFault("STORAGE_ERROR");}
 void systemFault(const std::string& reason){
  fault=true;hint=reason;state=State::ALARM;h.lock(false);unlocked=false;
  session=false;opened=false;heldBuzz=false;heldReported=false;clearAuth();h.buzzer(true);
 }
private:
 Hooks h;
 void save(bool lockout){if(!h.persistSecurity(failures,lockout))storageFault();}
 void clearAuth(){pinChecking=false;firstCredential.clear();firstMethod.clear();if(!session)sessionUser.clear();}
 bool valid(const Credential& c,std::string& reason)const{
  if(c.state!="ACTIVE"){reason="CREDENTIAL_REVOKED_OR_INACTIVE";return false;}const auto time=h.wallTime();
  if(time<=0){reason="TIME_UNTRUSTED";return false;}if(time<c.from||time>=c.until){reason="CREDENTIAL_EXPIRED_OR_NOT_YET_VALID";return false;}return true;
 }
 bool authorized(const User& u,std::string& reason)const{
  if(!u.enabled){reason="USER_DISABLED";return false;}const int64_t time=h.wallTime();if(time<=0){reason="TIME_UNTRUSTED";return false;}
  if(time<u.from||time>=u.until){reason="USER_EXPIRED_OR_NOT_YET_VALID";return false;}
  const int64_t local=time/1000+7*3600;const unsigned weekday=(local/86400+4)%7,minute=(local%86400)/60;
  if(!(u.mask&(1u<<weekday))||minute<u.start||minute>=u.end){reason="OUTSIDE_SCHEDULE";return false;}return true;
 }
 void recordBootDoor(uint64_t t){
  if(doorOpen){forced=true;state=State::ALARM;hint="DOOR_OPEN_AT_BOOT";h.buzzer(true);}
  if(!event("SYSTEM","INFO","DEVICE_RESTART"))return;
  if(doorOpen)event("SYSTEM","ALARM","DOOR_OPEN_AT_BOOT");
  else{state=lockoutActive?State::LOCKOUT:State::LOCKED;hint=lockoutActive?"LOCKOUT":"READY";}
  (void)t;
 }
 void deny(std::string reason,std::string method,bool authFailure,uint64_t t){
  const auto uid=sessionUser;clearAuth();state=State::AUTH_FAILED;hint=reason;
  if(!event(method,"DENIED",reason,uid))return;
  if(authFailure){++failures;save(false);if(fault)return;}
  if(failures>=config.settings.maxFailures){
   if(!lockoutActive){lockoutActive=true;lockoutAt=t;save(true);if(fault)return;event("SYSTEM","ALARM","LOCKOUT_STARTED",uid);}
   if(!fault)state=State::LOCKOUT;
  }else state=State::LOCKED;
 }
 bool grant(const User& u,const std::string& method,uint64_t t){
  if(!available())return false;
  if(!event(method,"INFO","AUTHORIZED",u.id))return false;
  state=State::AUTHORIZED;
  if(!h.lock(true)){hint="LOCK_DRIVER_NOT_READY";state=State::LOCKED;event(method,"DENIED",hint,u.id);clearAuth();return false;}
  if(h.monotonic)t=h.monotonic();
  // Freeze pulse/wait deadlines for this access session; config sync cannot extend it.
  activePulseMs=config.settings.unlockMs;
  activeWaitMs=config.settings.waitOpenMs?config.settings.waitOpenMs:activePulseMs;
  pinChecking=false;failures=0;save(false);if(fault)return false;
  session=true;sessionUser=u.id;firstCredential.clear();firstMethod.clear();
  opened=false;heldReported=false;heldBuzz=false;unlocked=true;unlockAt=t;
  state=State::UNLOCKED;hint="ACCESS_GRANTED";
  return event(method,"GRANTED",method=="REMOTE"?"REMOTE_UNLOCK":u.policy=="TWO_FACTOR"?"TWO_FACTOR_OK":"SINGLE_FACTOR_OK",u.id);
 }
 void relock(const std::string& reason){
  state=State::RELOCK;h.lock(false);unlocked=false;
  const auto uid=sessionUser;session=false;opened=false;heldBuzz=false;heldReported=false;
  clearAuth();h.buzzer(fault||forced);
  if(!event("SYSTEM","INFO",reason,uid))return;
  state=fault||forced?State::ALARM:lockoutActive?State::LOCKOUT:State::LOCKED;
  if(!fault)hint=forced?"FORCED_OPEN":lockoutActive?"LOCKOUT":"READY";
 }
 void forceOpen(uint64_t t){
  session=false;clearAuth();forced=true;hint="FORCED_OPEN";state=State::ALARM;
  h.lock(false);unlocked=false;h.buzzer(true);event("SYSTEM","ALARM","FORCED_OPEN");(void)t;
 }
};
}
