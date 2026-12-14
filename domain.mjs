// Quy tắc dùng chung cho backend; firmware sẽ áp dụng khi tích hợp phần cứng.
export const DEFAULT_SETTINGS=Object.freeze({authTimeoutSeconds:20,unlockSeconds:5,maxFailedAttempts:3,lockoutSeconds:30,doorHeldOpenSeconds:10,version:0});
export function settingsOf(s){return {...DEFAULT_SETTINGS,...(s?.settings||{}),version:s?.settings?.version||s?.version||0};}
export function validateSettings(b){
 const limits={authTimeoutSeconds:[5,120],unlockSeconds:[1,30],maxFailedAttempts:[3,10],lockoutSeconds:[10,3600]};
 const result={};for(const [key,[min,max]]of Object.entries(limits)){
  if(!Number.isInteger(b[key])||b[key]<min||b[key]>max)throw Object.assign(new Error(`Thông số ${key} phải là số nguyên từ ${min} đến ${max}.`),{status:400});result[key]=b[key];
 }if(b.doorHeldOpenSeconds!==10)throw Object.assign(new Error('doorHeldOpenSeconds được cố định ở 10 giây.'),{status:400});result.doorHeldOpenSeconds=10;return result;
}
export function commandState(c,time=Date.now()){return c.state==='PENDING'&&c.expiresAt<=time?'EXPIRED':c.state;}
export function activeCommand(c,time=Date.now()){return c.state==='CLAIMED'||(c.state==='PENDING'&&c.expiresAt>time);}
// A claimed delete may already have changed the physical sensor, even if its
// completion failed. Do not reactivate until deletion/reconciliation finishes.
export function fingerprintDeletionState(id,credential,commands,time=Date.now()){
 if(credential.templateDeleted===true)return 'DELETED';
 const jobs=Object.values(commands||{}).filter(c=>c.credentialId===id&&c.deviceId===credential.deviceId&&c.type==='DELETE_FINGERPRINT');
 if(jobs.some(c=>activeCommand(c,time)))return 'PENDING';
 if(jobs.some(c=>c.state==='EXECUTED'))return 'DELETED';
 if(jobs.some(c=>c.state==='FAILED'&&c.claimedAt))return 'UNCERTAIN';
 return 'NONE';
}
// Heartbeat confirms the full configuration snapshot, not just an elapsed wait.
export function credentialSyncState(credential,model,time=model.serverTime||Date.now()){
 const targetVersion=model.version||0;
 const ids=credential.deviceId?[credential.deviceId]:Object.keys(model.deviceStatus||{});
 const devices=ids.map(deviceId=>{
  const device=model.deviceStatus?.[deviceId];
  const online=Boolean(device?.lastSeen&&time-device.lastSeen<15000);
  const applied=Number.isInteger(device?.appliedVersion)&&device.appliedVersion>=targetVersion;
  return {deviceId,state:applied?'SYNCED':online?'WAITING':'OFFLINE',online,
   confirmedAt:applied&&Number.isSafeInteger(device.configConfirmedAt)?device.configConfirmedAt:null};
 });
 const synced=devices.length>0&&devices.every(d=>d.state==='SYNCED');
 return {state:synced?'SYNCED':devices.some(d=>d.state==='OFFLINE')||!devices.length?'OFFLINE':'WAITING',
  online:devices.length>0&&devices.every(d=>d.online),
  confirmedAt:synced&&devices.every(d=>d.confirmedAt!==null)?Math.max(...devices.map(d=>d.confirmedAt)):null,
  targetVersion,devices};
}
export function isAlarm(e){return ['ALARM','LOCKOUT'].includes(e?.result)||['FORCED_OPEN','DOOR_FORCED_OPEN','DOOR_HELD_OPEN','DOOR_OPEN_AT_BOOT','HELD_OPEN','TAMPER','LOCKOUT','LOCKOUT_STARTED'].includes(e?.reason);}
export function inSchedule(schedule,time=Date.now()){
 if(!schedule||schedule.timezone!=='Asia/Ho_Chi_Minh')return false;
 const d=new Date(time+7*3600000),minute=d.getUTCHours()*60+d.getUTCMinutes();
 return Boolean(schedule.daysMask&(1<<d.getUTCDay()))&&minute>=schedule.startMinute&&minute<schedule.endMinute;
}
export function readiness(user,credentials,time=Date.now()){
 const available=Object.values(credentials||{}).filter(c=>c.userId===user.id&&c.state==='ACTIVE'&&c.validFrom<=time&&time<c.validUntil);
 const types=new Set(available.map(c=>c.type));const missing=user.policy==='TWO_FACTOR'?(user.factorPair==='RFID_PIN'?['RFID','PIN']:['FINGERPRINT','PIN']).filter(t=>!types.has(t)):types.size?[]:['ANY'];
 if(!user.enabled)return {code:'DISABLED',missing};
 if(time<user.validFrom)return {code:'NOT_YET_VALID',missing};if(time>=user.validUntil)return {code:'EXPIRED',missing};
 if(missing.length)return {code:'MISSING_CREDENTIAL',missing};
 if(!inSchedule(user.schedule,time))return {code:'OUTSIDE_SCHEDULE',missing};
 return {code:'CONFIG_READY',missing}; // Chỉ là đánh giá cấu hình, không phải kết quả xác thực/khóa vật lý.
}
export function projectModel(source,account,uid,time=Date.now()){
 const s=source||{},settings=settingsOf(s),session={uid,role:account.role,displayName:account.displayName||'',accessUserId:account.accessUserId||null};
 if(account.role==='Administrator')return {version:s.version||0,settings,session,serverTime:time,users:s.users||{},credentials:s.credentials||{},commands:s.commands||{},deviceStatus:s.deviceStatus||{},audit:s.audit||{},accessEvents:s.accessEvents||{},alertAcknowledgements:s.alertAcknowledgements||{}};
 const userId=account.accessUserId;
 const users=userId&&s.users?.[userId]?{[userId]:s.users[userId]}:{};
 const credentials=Object.fromEntries(Object.entries(s.credentials||{}).filter(([,c])=>userId&&c.userId===userId));
 const accessEvents={};for(const [deviceId,events]of Object.entries(s.accessEvents||{})){
  const own=Object.fromEntries(Object.entries(events).filter(([,e])=>userId&&e.userId===userId));if(Object.keys(own).length)accessEvents[deviceId]=own;
 }
 return {version:s.version||0,settings,session,serverTime:time,users,credentials,accessEvents,commands:{},deviceStatus:{},audit:{},alertAcknowledgements:{}};
}
