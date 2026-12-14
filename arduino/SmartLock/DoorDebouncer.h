#pragma once
#include <cstdint>
namespace smartlock {
// Pure logic: HIGH/open, LOW/closed. Initial level is unknown until stable.
class DoorDebouncer {
 bool started=false,raw=false,stable=false,known=false;
 uint64_t changedAt=0,bootAt=0;
 uint32_t debounceMs,bootStableMs;
public:
 explicit DoorDebouncer(uint32_t debounce=40,uint32_t bootStable=400):debounceMs(debounce),bootStableMs(bootStable){}
 bool update(bool open,uint64_t t){
  if(!started){started=true;raw=open;changedAt=bootAt=t;return false;}
  if(open!=raw){raw=open;changedAt=t;return false;}
  if(t-changedAt<debounceMs)return false;
  if(!known){if(t-bootAt<bootStableMs)return false;stable=raw;known=true;return true;}
  if(stable==raw)return false;
  stable=raw;return true;
 }
 bool ready()const{return known;}
 bool isOpen()const{return stable;}
};
}
