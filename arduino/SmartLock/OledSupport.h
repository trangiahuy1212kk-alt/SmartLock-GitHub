#pragma once
// Static object and native calls match the user-verified OLED/keypad/WiFi test.
static bool oledInitAttempted=false;
static bool oledBegin(uint64_t){
 if(oledInitAttempted)return oledReady;
 oledInitAttempted=true;
 #if SMARTLOCK_OLED_SH1106
 oledReady=display->begin(0x3C,true);
 #else
 oledReady=display->begin(SSD1306_SWITCHCAPVCC,0x3C);
 #endif
 if(!oledReady){Serial.println("OLED_INIT_FAILED: reset to retry");return false;}
 display->setTextWrap(false);
 Serial.println("SMARTLOCK_OLED_NATIVE_V3: OLED initialized");
 return true;
}
static void oledPresent(uint64_t){
 if(oledReady)display->display();
}

// Reserve y=8..23 around the user's damaged horizontal band.
// Each default-font row is 8 pixels tall; the footer ends exactly at y=63.
static constexpr int OLED_ROW_Y[]={0,24,32,40,48,56};
static constexpr unsigned OLED_TEXT_COLUMNS=21;
static String oledPreviousLine[6];
static uint64_t oledLineChangedAt[6]={};
static void oledLine(unsigned row,const String& text,uint64_t t){
 if(row>=6)return;
 if(oledPreviousLine[row]!=text){oledPreviousLine[row]=text;oledLineChangedAt[row]=t;}
 unsigned offset=0;
 if(text.length()>OLED_TEXT_COLUMNS){
  unsigned distance=text.length()-OLED_TEXT_COLUMNS;
  uint64_t cycle=2400ULL+uint64_t(distance)*300;
  uint64_t phase=(t-oledLineChangedAt[row])%cycle;
  if(phase>1200)offset=std::min<unsigned>(distance,unsigned((phase-1200)/300));
 }
 display->setCursor(0,OLED_ROW_Y[row]);
 display->print(text.substring(offset,offset+OLED_TEXT_COLUMNS));
}
