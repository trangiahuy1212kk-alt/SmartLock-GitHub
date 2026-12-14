import https from 'node:https';
import http from 'node:http';
import {readFile} from 'node:fs/promises';
import {randomBytes,randomUUID,pbkdf2,createHash} from 'node:crypto';
import {promisify} from 'node:util';
import {initializeApp,applicationDefault} from 'firebase-admin/app';
import {getAuth} from 'firebase-admin/auth';
import {getDatabase} from 'firebase-admin/database';
import {settingsOf,validateSettings,projectModel,activeCommand,isAlarm,fingerprintDeletionState} from './domain.mjs';

initializeApp({credential:applicationDefault(),projectId:'smartlock-doan2',databaseURL:'https://smartlock-doan2-default-rtdb.asia-southeast1.firebasedatabase.app'});
const db=getDatabase(), auth=getAuth(), derive=promisify(pbkdf2);
const iterations=210000; // Stored with verifier; calibrate ESP32 during integration.
const fail=(message,status=400)=>Object.assign(new Error(message),{status});
const assert=(ok,message,status=400)=>{if(!ok)throw fail(message,status);};
const key=v=>typeof v==='string'&&/^[A-Za-z0-9_-]{1,80}$/.test(v);
const field=(v,max=80)=>typeof v==='string'&&v.trim().length>0&&v.length<=max;
const now=()=>Date.now();
const fresh=s=>s?.lastSeen&&now()-s.lastSeen<15000;
function prepare(s){s ||= {};for(const k of ['users','credentials','pinSecrets','audit','commands','deviceStatus','accessEvents','fpTemplates','alertAcknowledgements'])s[k] ||= {};s.version ||= 0;return s;}
function event(s,actor,type,details,id){s.audit[id]={eventId:id,actor,type,details,timestamp:now()};}
// One-door prototype: transaction at /control keeps configuration, version,
// credential uniqueness, secrets and administrative audit atomic.
async function change(actor,type,details,operation,config=true){
 const id=randomUUID(); let issue;
 const location=db.ref('control');
 const seed=(await location.get()).val();
 const result=await location.transaction(current=>{
  issue=null;const s=prepare(current ?? structuredClone(seed));
  try{operation(s);if(config)s.version++;event(s,actor,type,details,id);return s;}
  catch(e){issue=e;return;}
 },undefined,false);
 if(!result.committed)throw issue||fail('Thao tác xung đột; thử lại.',409);
 return {ok:true,version:result.snapshot.val().version};
}
function validateUser(b){
 assert(/^U\d{3}$/.test(b.id),'Mã người dùng có dạng U001.');
 assert(field(b.name),'Tên không hợp lệ.');
 assert(['User','Administrator'].includes(b.role),'Vai trò không hợp lệ.');
 assert(typeof b.enabled==='boolean','Trạng thái không hợp lệ.');
 assert(['SINGLE_FACTOR','TWO_FACTOR'].includes(b.policy),'Chế độ xác thực không hợp lệ.');
 assert(b.policy==='SINGLE_FACTOR'?b.factorPair==='NONE':['RFID_PIN','FINGERPRINT_PIN'].includes(b.factorPair),'Cặp yếu tố không hợp lệ.');
 const allowedFactors=b.policy==='TWO_FACTOR'?(b.factorPair==='RFID_PIN'?['RFID','PIN']:['FINGERPRINT','PIN']):(Array.isArray(b.allowedFactors)?b.allowedFactors:['FINGERPRINT','RFID','PIN']);
 assert(allowedFactors.length>0&&allowedFactors.every(x=>['FINGERPRINT','RFID','PIN'].includes(x))&&new Set(allowedFactors).size===allowedFactors.length,'Chọn ít nhất một phương thức xác thực hợp lệ.');
 assert(Number.isSafeInteger(b.validFrom)&&Number.isSafeInteger(b.validUntil)&&b.validUntil>b.validFrom,'Thời hạn không hợp lệ.');
 assert(b.schedule?.timezone==='Asia/Ho_Chi_Minh','Múi giờ lịch truy cập không hợp lệ.');
 assert(Number.isInteger(b.schedule.daysMask)&&b.schedule.daysMask>=1&&b.schedule.daysMask<=127,'Chọn ít nhất một ngày.');
 assert(Number.isInteger(b.schedule.startMinute)&&Number.isInteger(b.schedule.endMinute)&&b.schedule.startMinute>=0&&b.schedule.endMinute<=1440&&b.schedule.endMinute>b.schedule.startMinute,'Khung giờ trong cùng ngày không hợp lệ.');
 return {id:b.id,name:b.name.trim(),role:b.role,enabled:b.enabled,policy:b.policy,factorPair:b.factorPair,allowedFactors,validFrom:b.validFrom,validUntil:b.validUntil,schedule:b.schedule};
}
function allowedFactorsFor(user){return user.policy==='TWO_FACTOR'?(user.factorPair==='RFID_PIN'?['RFID','PIN']:['FINGERPRINT','PIN']):(Array.isArray(user.allowedFactors)?user.allowedFactors:['FINGERPRINT','RFID','PIN']);}
async function account(uid){const a=(await db.ref(`accounts/${uid}`).get()).val();assert(a?.enabled===true&&['Administrator','User'].includes(a.role),'Tài khoản chưa được cấp quyền hoặc đã vô hiệu hóa.',403);return a;}
function publicAccount(uid,a){return {uid,role:a.role,enabled:a.enabled===true,displayName:a.displayName||'',email:a.email||'',accessUserId:a.accessUserId||null,updatedAt:a.updatedAt||0};}
async function saveAccount(actor,b,authUser){
 assert(typeof b.uid==='string'&&/^[A-Za-z0-9_-]{1,128}$/.test(b.uid),'UID tài khoản không hợp lệ.');
 assert(['Administrator','User'].includes(b.role)&&typeof b.enabled==='boolean','Vai trò/trạng thái tài khoản không hợp lệ.');
 assert(field(b.displayName),'Tên tài khoản không hợp lệ.');
 assert(!authUser.disabled||!b.enabled,'Tài khoản đang bị tắt trong Firebase Authentication; hãy bật lại tại Console trước.',409);
 assert(!b.accessUserId||/^U\d{3}$/.test(b.accessUserId),'Mã người dùng liên kết không hợp lệ.');
 assert(b.uid!==actor||(b.role==='Administrator'&&b.enabled),'Không thể tự hạ quyền hoặc vô hiệu hóa tài khoản Admin đang dùng.',409);
 const id=randomUUID(),root=db.ref();const seed=(await root.get()).val();let issue;
 const result=await root.transaction(current=>{
  issue=null;const r=current??structuredClone(seed)??{};r.accounts ||= {};r.control=prepare(r.control);
  try{
   const old=r.accounts[b.uid];assert(old?(old.updatedAt||0)===b.expectedUpdatedAt:b.expectedUpdatedAt===null,'Tài khoản đã thay đổi hoặc đã tồn tại; hãy tải lại.',409);
   assert(!r.deviceAccounts?.[b.uid],'Không dùng tài khoản thiết bị làm tài khoản dashboard.',409);
   if(b.accessUserId)assert(r.control.users[b.accessUserId],'Người dùng liên kết không tồn tại.',404);
   r.accounts[b.uid]={role:b.role,enabled:b.enabled,displayName:b.displayName.trim(),email:authUser.email||'',accessUserId:b.accessUserId||null,updatedAt:now(),updatedBy:actor};
   assert(Object.values(r.accounts).some(a=>a.enabled===true&&a.role==='Administrator'),'Phải giữ ít nhất một Admin đang hoạt động.',409);
   event(r.control,actor,'ACCOUNT_SAVED',{accountUid:b.uid,role:b.role,enabled:b.enabled,userId:b.accessUserId||null},id);return r;
  }catch(e){issue=e;return;}
 },undefined,false);
 if(!result.committed)throw issue||fail('Thao tác tài khoản xung đột; thử lại.',409);return {ok:true};
}
async function removeAccount(actor,b){
 assert(typeof b.uid==='string'&&/^[A-Za-z0-9_-]{1,128}$/.test(b.uid),'UID tài khoản không hợp lệ.');
 assert(b.uid!==actor,'Không thể xóa tài khoản Admin đang đăng nhập.',409);
 assert(Number.isFinite(b.expectedUpdatedAt),'Thiếu phiên bản tài khoản; hãy tải lại.',400);
 const root=db.ref(),seed=(await root.get()).val();let issue;
 const result=await root.transaction(current=>{
  issue=null;const r=current??structuredClone(seed)??{};r.accounts ||= {};r.control=prepare(r.control);
  try{
   const target=r.accounts[b.uid];assert(target,'Tài khoản không tồn tại hoặc đã bị xóa.',404);
   assert((target.updatedAt||0)===b.expectedUpdatedAt,'Tài khoản đã thay đổi; hãy tải lại rồi thử lại.',409);
   assert(!r.deviceAccounts?.[b.uid],'UID này là tài khoản thiết bị; không thể xóa ở đây.',409);
   if(target.role==='Administrator'&&target.enabled===true){
    const otherAdmins=Object.entries(r.accounts).some(([id,a])=>id!==b.uid&&a?.role==='Administrator'&&a.enabled===true);
    assert(otherAdmins,'Không thể xóa Admin đang hoạt động cuối cùng.',409);
   }
   delete r.accounts[b.uid];
   const auditId=randomUUID();event(r.control,actor,'ACCOUNT_DELETED',{accountUid:b.uid,role:target.role,accessUserId:target.accessUserId||null},auditId);
   return r;
  }catch(e){issue=e;return;}
 },undefined,false);
 if(!result.committed)throw issue||fail('Xóa tài khoản bị xung đột; hãy tải lại rồi thử lại.',409);
 try{await auth.deleteUser(b.uid);return {ok:true,authDeleted:true};}
 catch(e){if(e.code==='auth/user-not-found')return {ok:true,authDeleted:false};return {ok:true,authDeleted:false,warning:'Đã xóa quyền dashboard nhưng chưa xóa được người dùng trong Firebase Authentication.'};}
}
async function body(req){let data='';for await(const chunk of req){data+=chunk;assert(Buffer.byteLength(data)<=32768,'Yêu cầu quá lớn.',413);}try{const parsed=data?JSON.parse(data):{};assert(parsed&&typeof parsed==='object'&&!Array.isArray(parsed),'Nội dung yêu cầu phải là một đối tượng JSON.');return parsed;}catch{throw fail('JSON không hợp lệ.');}}
async function identity(req){
 const bearer=req.headers.authorization||'';assert(bearer.startsWith('Bearer '),'Cần đăng nhập.',401);
 let token;try{token=await auth.verifyIdToken(bearer.slice(7),true);}catch{throw fail('Phiên đăng nhập không hợp lệ.',401);}
 return token.uid;
}
async function admin(uid){const a=(await db.ref(`accounts/${uid}`).get()).val();assert(a?.enabled===true&&a.role==='Administrator','Không có quyền quản trị viên.',403);}
async function device(uid){const a=(await db.ref(`deviceAccounts/${uid}`).get()).val();assert(a?.enabled===true&&key(a.deviceId),'Thiết bị chưa được cấp quyền.',403);return a.deviceId;}
async function api(req,path){
 const uid=await identity(req);const b=req.method==='POST'?await body(req):{};
 if(path.startsWith('/api/device/')){
  const deviceId=await device(uid);
  if(path==='/api/device/config'&&req.method==='GET'){
   const s=prepare((await db.ref('control').get()).val());
   return {version:s.version,users:s.users,credentials:s.credentials,pinVerifiers:s.pinSecrets,deviceId,serverTime:now(),settings:settingsOf(s)};
  }
  if(path==='/api/device/recover'&&req.method==='POST'){
   assert(Number.isSafeInteger(b.before)&&b.before>0&&b.before<=now()+5000,'Mốc khôi phục không hợp lệ.');
   const commands=(await db.ref('control/commands').get()).val()||{};
   // Read-only recovery. The device reports failure for missing local records;
   // never re-execute an old claimed command after a reboot.
   return {commands:Object.values(commands).filter(c=>c.deviceId===deviceId&&c.claimedBy===uid&&c.state==='CLAIMED'&&(c.claimedAt||0)<b.before).slice(0,4).map(c=>({...c,recoveryOnly:true}))};
  }
  if(path==='/api/device/heartbeat'&&req.method==='POST'){
   assert(['OPEN','CLOSED'].includes(b.doorState)&&['LOCKED','UNLOCKED'].includes(b.lockState),'Trạng thái không hợp lệ.');
   assert(Number.isInteger(b.appliedVersion)&&b.appliedVersion>=0,'Phiên bản không hợp lệ.');
   const receivedAt=now();
   await db.ref(`control/deviceStatus/${deviceId}`).transaction(previous=>({
    doorState:b.doorState,lockOutput:['LOCKED','UNLOCKED'].includes(b.lockOutput)?b.lockOutput:b.lockState,lockState:b.lockState,systemState:typeof b.systemState==='string'?b.systemState.slice(0,32):'UNKNOWN',
    appliedVersion:b.appliedVersion,lastSeen:receivedAt,
    configConfirmedAt:previous?.appliedVersion===b.appliedVersion&&Number.isSafeInteger(previous.configConfirmedAt)?previous.configConfirmedAt:receivedAt
   }),undefined,false);
   return {ok:true};
  }
  if(path==='/api/device/events'&&req.method==='POST'){
   assert(Array.isArray(b.events)&&b.events.length<=50,'Tối đa 50 sự kiện mỗi lần.');
   const accepted=[];
   for(const [index,e] of b.events.entries()){
    assert(key(e.eventId)&&Number.isSafeInteger(e.timestamp)&&(e.timestamp>0||(e.timestamp===0&&e.timeQuality==='UNTRUSTED'&&key(e.bootId)&&Number.isSafeInteger(e.uptimeMillis)&&e.uptimeMillis>=0)),'Mã sự kiện/thời gian không hợp lệ.');
    if(e.timeQuality!==undefined)assert(['SYNCED','RECONSTRUCTED','UNTRUSTED'].includes(e.timeQuality),'Chất lượng thời gian không hợp lệ.');
    assert(field(e.method,40)&&field(e.result,40),`Sự kiện ${e.eventId||`#${index+1}`} thiếu hoặc sai trường method/result.`);
    const reasonMissing=e.reason==null||(typeof e.reason==='string'&&!e.reason.trim());
    assert(reasonMissing||field(e.reason,80),`Sự kiện ${e.eventId||`#${index+1}`} có trường reason không hợp lệ.`);
    const reason=reasonMissing?'LEGACY_REASON_MISSING':e.reason;
    if(reasonMissing)console.warn(`DEVICE_EVENT_NORMALIZED eventId=${e.eventId}: missing reason stored as LEGACY_REASON_MISSING`);
    assert(['OPEN','CLOSED','UNKNOWN'].includes(e.doorState)&&['ONLINE','OFFLINE'].includes(e.networkState),'Trạng thái sự kiện không hợp lệ.');
    assert(e.userId==null||/^U\d{3}$/.test(e.userId),'Mã người dùng không hợp lệ.');
    let record={eventId:e.eventId,deviceId,userId:e.userId||null,timestamp:e.timestamp,method:e.method,result:e.result,reason,doorState:e.doorState,networkState:e.networkState,...(e.timeQuality?{timeQuality:e.timeQuality,bootId:String(e.bootId||''),uptimeMillis:e.uptimeMillis||0}:{})};
    let eventKey=e.eventId;
    let r=await db.ref(`control/accessEvents/${deviceId}/${eventKey}`).transaction(current=>current||record,undefined,false);
    if(!r.committed){
     const current=(await db.ref(`control/accessEvents/${deviceId}/${eventKey}`).get()).val();
     if(!current||Object.keys(record).some(k=>(current[k]??null)!==(record[k]??null))){
      // Keep both records when an older device boot counter reuses an event ID.
      // The original event remains untouched; the suffix makes this payload independently visible.
      const suffix=createHash('sha256').update(JSON.stringify(record)).digest('hex').slice(0,12);
      eventKey=`${e.eventId}-dup-${suffix}`;
      record={...record,eventId:eventKey};
      const duplicate=await db.ref(`control/accessEvents/${deviceId}/${eventKey}`).transaction(current=>current||record,undefined,false);
      if(!duplicate.committed){
       const existing=(await db.ref(`control/accessEvents/${deviceId}/${eventKey}`).get()).val();
       assert(existing&&Object.keys(record).every(k=>(existing[k]??null)===(record[k]??null)),'Không thể lưu sự kiện trùng an toàn.',409);
      }
      console.warn(`DEVICE_EVENT_ID_COLLISION original=${e.eventId} stored=${eventKey}`);
     }
    }
    accepted.push(e.eventId);
   }return {ok:true,accepted};
  }
  if(path==='/api/device/claim'&&req.method==='POST'){
   let claimed=null;const deviceStatus=(await db.ref(`control/deviceStatus/${deviceId}`).get()).val();
   await db.ref('control/commands').transaction(current=>{
    claimed=null;current ||= {};
    for(const c of Object.values(current)){
     if(c.deviceId!==deviceId||c.state!=='PENDING')continue;
     if(c.expiresAt<=now()){c.state='EXPIRED';continue;}
     if((deviceStatus?.appliedVersion??-1)<(c.requiredConfigVersion||0))continue;
     if(c.type==='REMOTE_UNLOCK'){
      // Device MUST additionally enforce its physical/system state before actuation.
      if(b.systemState!=='LOCKED'||!fresh(deviceStatus)||deviceStatus.doorState!=='CLOSED'||deviceStatus.lockState!=='LOCKED'||deviceStatus.systemState!=='LOCKED')continue;
     }
     c.state='CLAIMED';c.claimedAt=now();c.claimedBy=uid;claimed={...c};break;
    }return current;
   },undefined,false);return {command:claimed};
  }
  if(path==='/api/device/complete'&&req.method==='POST'){
   assert(key(b.commandId)&&['EXECUTED','FAILED'].includes(b.state),'Kết quả lệnh không hợp lệ.');
   const previous=(await db.ref(`control/commands/${b.commandId}`).get()).val();
   if(previous&&previous.deviceId===deviceId&&previous.claimedBy===uid&&previous.state===b.state&&previous.reason===(typeof b.reason==='string'?b.reason.slice(0,80):'')&&(previous.reportedTemplateId??null)===(b.templateId??null))return {ok:true,duplicate:true};
   return await change(uid,'DEVICE_COMMAND_RESULT',{commandId:b.commandId,state:b.state},s=>{
    const c=s.commands[b.commandId];assert(c&&c.deviceId===deviceId&&c.claimedBy===uid&&c.state==='CLAIMED','Lệnh không thuộc phiên xử lý.',409);
    if(c.type==='REMOTE_UNLOCK')c.reportedAfterExpiry=now()>=c.expiresAt; // ACK có thể đến muộn; firmware phải kiểm tra TTL trước actuation.
    if(b.templateId!==undefined){assert(Number.isInteger(b.templateId)&&b.templateId>0&&b.templateId<=162,'Mã mẫu vân tay không hợp lệ.');c.reportedTemplateId=b.templateId;}
    c.state=b.state;c.completedAt=now();c.reason=typeof b.reason==='string'?b.reason.slice(0,80):'';
    if(c.type==='DELETE_FINGERPRINT'&&b.state==='EXECUTED'){
     const credential=s.credentials[c.credentialId];
     assert(credential&&credential.type==='FINGERPRINT'&&credential.deviceId===deviceId&&credential.state==='REVOKED'&&credential.templateId===c.templateId,'Thông tin xác thực chưa cho phép xóa mẫu.',409);
     assert(b.templateId===undefined||b.templateId===c.templateId,'Kết quả xóa không đúng ô mẫu.',409);
     delete s.fpTemplates[`${deviceId}_${c.templateId}`];
     delete s.credentials[c.credentialId];
    }
    if(c.type==='ENROLL_FINGERPRINT'&&b.state==='EXECUTED'){
     assert(Number.isInteger(b.templateId)&&b.templateId>0&&b.templateId<=162,'Mã mẫu vân tay không hợp lệ.');
     const index=`${deviceId}_${b.templateId}`;assert(!s.fpTemplates[index],'Mẫu vân tay đã được cấp.',409);
     assert(s.users[c.userId],'Người dùng không còn tồn tại.',409);
     const id=c.credentialId;s.fpTemplates[index]=id;
     s.credentials[id]={id,userId:c.userId,type:'FINGERPRINT',deviceId,templateId:b.templateId,state:'ENROLLED',validFrom:c.validFrom,validUntil:c.validUntil,createdAt:now()};
    }
   },true);
  }
  throw fail('API thiết bị không tồn tại.',404);
 }
 const a=await account(uid);
 if(path==='/api/model'&&req.method==='GET'){
  const source=(await db.ref('control').get()).val();const model=projectModel(source,a,uid);
  if(a.role==='Administrator'){const accounts=(await db.ref('accounts').get()).val()||{};model.accounts=Object.fromEntries(Object.entries(accounts).map(([id,value])=>[id,publicAccount(id,value)]));}
  return model;
 }
 await admin(uid);
 assert(req.method==='POST','Phương thức không hợp lệ.',405);
 if(path==='/api/account/create'){
  assert(field(b.email,254)&&typeof b.password==='string'&&b.password.length>=12&&b.password.length<=128,'Email và mật khẩu tối thiểu 12 ký tự là bắt buộc.');
  assert(['Administrator','User'].includes(b.role)&&typeof b.enabled==='boolean'&&field(b.displayName),'Thông tin tài khoản không hợp lệ.');
  let created;try{created=await auth.createUser({email:b.email.trim(),password:b.password,displayName:b.displayName.trim()});}catch(e){throw fail(e.code==='auth/email-already-exists'?'Email đã tồn tại. Dùng chức năng liên kết UID.':e.code==='auth/invalid-email'?'Email không hợp lệ.':'Không tạo được tài khoản Authentication. Kiểm tra cấu hình và mật khẩu.');}finally{b.password='';}
  try{return await saveAccount(uid,{...b,uid:created.uid,expectedUpdatedAt:null},created);}catch(e){await auth.deleteUser(created.uid).catch(()=>{});throw e;}
 }
 if(path==='/api/account/save'){
  assert(typeof b.uid==='string'&&/^[A-Za-z0-9_-]{1,128}$/.test(b.uid),'UID tài khoản không hợp lệ.');
  let target;try{target=await auth.getUser(b.uid);}catch{throw fail('Không tìm thấy UID trong Firebase Authentication.',404);}
  return saveAccount(uid,b,target);
 }
 if(path==='/api/account/delete')return removeAccount(uid,b);
 if(path==='/api/settings/save'){
  const settings=validateSettings(b);
  return change(uid,'SETTINGS_SAVED',settings,s=>{
   assert(settingsOf(s).version===b.expectedVersion,'Thông số đã thay đổi; hãy tải lại.',409);
   s.settings={...settings,version:settingsOf(s).version+1,updatedAt:now(),updatedBy:uid};
  });
 }
 if(path==='/api/credential/validity'){
  assert(key(b.id)&&Number.isSafeInteger(b.validFrom)&&Number.isSafeInteger(b.validUntil)&&b.validUntil>b.validFrom,'Thời hạn thông tin xác thực không hợp lệ.');
  return change(uid,'CREDENTIAL_VALIDITY_SAVED',{credentialId:b.id},s=>{
   const c=s.credentials[b.id];assert(c,'Thông tin xác thực không tồn tại.',404);
   assert(c.state!=='REVOKED'||c.type==='FINGERPRINT','Thông tin xác thực đã thu hồi không được sửa thời hạn.');
   if(c.type==='FINGERPRINT')assert(fingerprintDeletionState(b.id,c,s.commands)==='NONE','Mẫu đang xóa hoặc chưa xác nhận còn tồn tại; không sửa thời hạn.',409);
   assert(c.state===b.expectedState&&(c.updatedAt||c.createdAt||0)===b.expectedUpdatedAt,'Thông tin xác thực đã thay đổi; hãy tải lại.',409);
   c.validFrom=b.validFrom;c.validUntil=b.validUntil;c.updatedAt=now();
  });
 }
 if(path==='/api/command/cancel'){
  assert(key(b.id),'Mã lệnh không hợp lệ.');
  return change(uid,'COMMAND_CANCELLED',{commandId:b.id},s=>{
   const c=s.commands[b.id];assert(c&&c.state==='PENDING'&&c.expiresAt>now(),'Chỉ hủy được lệnh đang chờ và chưa hết hạn.',409);
   c.state='CANCELLED';c.cancelledAt=now();c.cancelledBy=uid;
  },false);
 }
 if(path==='/api/alert/acknowledge'){
  assert(key(b.deviceId)&&key(b.eventId),'Mã cảnh báo không hợp lệ.');
  const ackId=createHash('sha256').update(`${b.deviceId}/${b.eventId}`).digest('hex');
  return change(uid,'ALERT_ACKNOWLEDGED',{deviceId:b.deviceId,eventId:b.eventId},s=>{
   const e=s.accessEvents[b.deviceId]?.[b.eventId];assert(e&&isAlarm(e),'Không tìm thấy sự kiện cảnh báo.',404);
   s.alertAcknowledgements[ackId] ||= {deviceId:b.deviceId,eventId:b.eventId,acknowledgedAt:now(),acknowledgedBy:uid};
  },false);
 }
 if(path==='/api/import-users'){
  const old=(await db.ref('accessUsers').get()).val()||{};
  return change(uid,'IMPORT_USERS',{},s=>{
   for(const [id,u]of Object.entries(old)){
    if(s.users[id])continue;
    const user=validateUser({...u,id,schedule:u.schedule||{timezone:'Asia/Ho_Chi_Minh',daysMask:127,startMinute:0,endMinute:1440}});
    s.users[id]={...user,version:1,updatedAt:now(),updatedBy:uid};
   }
  });
 }
 if(path==='/api/user/save'){
  const user=validateUser(b);
  return change(uid,'USER_SAVED',{userId:user.id},s=>{
   const current=s.users[user.id];assert(current?current.version===b.expectedVersion:b.expectedVersion===null,'Người dùng trùng mã hoặc đã được sửa; hãy tải lại.',409);
   s.users[user.id]={...user,version:(current?.version||0)+1,updatedAt:now(),updatedBy:uid};
  });
 }
 if(path==='/api/user/delete'){
  assert(/^U\d{3}$/.test(b.id),'Mã người dùng không hợp lệ.');
  const linked=(await db.ref('accounts').get()).val()||{};assert(!Object.values(linked).some(a=>a.accessUserId===b.id),'Hãy bỏ liên kết tài khoản web trước khi xóa người dùng.',409);
  return change(uid,'USER_DELETED',{userId:b.id},s=>{
   assert(s.users[b.id]&&s.users[b.id].version===b.expectedVersion,'Người dùng đã thay đổi.',409);
   assert(!Object.values(s.credentials).some(c=>c.userId===b.id),'Thu hồi và xóa các thông tin xác thực trước.',409);
   assert(!Object.values(s.commands).some(c=>c.userId===b.id&&activeCommand(c)),'Còn lệnh vân tay chưa hoàn tất.',409);
   delete s.users[b.id];
  });
 }
 if(path==='/api/credential/create'){
  assert(/^U\d{3}$/.test(b.userId)&&['RFID','PIN'].includes(b.type),'Người dùng/loại thông tin xác thực không hợp lệ.');
  assert(Number.isSafeInteger(b.validFrom)&&Number.isSafeInteger(b.validUntil)&&b.validUntil>b.validFrom,'Thời hạn thông tin xác thực không hợp lệ.');
  const id=randomUUID();let verifier;let cardUid;
  if(b.type==='RFID'){cardUid=String(b.uid||'').replace(/[:\s]/g,'').toUpperCase();assert(/^(?:[0-9A-F]{8}|[0-9A-F]{14}|[0-9A-F]{20})$/.test(cardUid),'UID phải gồm 4, 7 hoặc 10 byte hex.');}
  else{
   assert(typeof b.pin==='string'&&/^\d{6,10}$/.test(b.pin),'PIN phải gồm 6–10 chữ số.');
   const salt=randomBytes(16);const hash=await derive(b.pin,salt,iterations,32,'sha256');
   verifier={algorithm:'PBKDF2_HMAC_SHA256',iterations,saltHex:salt.toString('hex'),hashHex:hash.toString('hex')};
   b.pin='';
  }
  return change(uid,'CREDENTIAL_ENROLLED',{credentialId:id,userId:b.userId,type:b.type},s=>{
   const user=s.users[b.userId];assert(user,'Người dùng không tồn tại.',404);assert(allowedFactorsFor(user).includes(b.type),`Chính sách của ${b.userId} không cho phép đăng ký ${b.type}.`,409);
   if(cardUid)assert(!Object.values(s.credentials).some(c=>c.type==='RFID'&&c.uid===cardUid),'UID đã được đăng ký; thu hồi và xóa trước khi cấp lại.',409);
   if(verifier)assert(!Object.values(s.credentials).some(c=>c.type==='PIN'&&c.userId===b.userId),'Người dùng đã có PIN; thu hồi và xóa để thay PIN.',409);
   s.credentials[id]={id,userId:b.userId,type:b.type,state:'ENROLLED',validFrom:b.validFrom,validUntil:b.validUntil,createdAt:now(),...(cardUid?{uid:cardUid}:{})};
   if(verifier)s.pinSecrets[id]=verifier;
  });
 }
 if(path==='/api/credential/state'){
  assert(key(b.id)&&['ACTIVE','REVOKED','DELETE'].includes(b.action),'Thao tác thông tin xác thực không hợp lệ.');
  return change(uid,'CREDENTIAL_'+b.action,{credentialId:b.id},s=>{
   const c=s.credentials[b.id];assert(c,'Thông tin xác thực không tồn tại.',404);
   if(b.expectedState!==undefined)assert(c.state===b.expectedState,'Trạng thái đã thay đổi; hãy tải lại.',409);
   if(b.action==='DELETE'){
    assert(c.state==='REVOKED','Phải thu hồi trước khi xóa.');
    if(c.type==='FINGERPRINT'){
     assert(c.templateDeleted===true,'Phải xác nhận xóa mẫu trên mô-đun trước.',409);
     delete s.fpTemplates[`${c.deviceId}_${c.templateId}`];
    }
    delete s.credentials[b.id];delete s.pinSecrets[b.id];return;
   }
   if(b.action==='ACTIVE'){
    if(c.type==='FINGERPRINT'){
     assert(['ENROLLED','REVOKED'].includes(c.state),'Vân tay không ở trạng thái cho phép kích hoạt.');
     assert(fingerprintDeletionState(b.id,c,s.commands)==='NONE','Đang xóa hoặc chưa xác nhận mẫu còn tồn tại; không thể kích hoạt lại.',409);
    }else assert(['ENROLLED','REVOKED'].includes(c.state),'Thông tin xác thực không ở trạng thái cho phép kích hoạt lại.');
   }
   c.state=b.action;c.updatedAt=now();
  });
 }
 if(path==='/api/fingerprint/enroll'){
  assert(key(b.deviceId)&&/^U\d{3}$/.test(b.userId),'Thiết bị/người dùng không hợp lệ.');
  assert(Number.isSafeInteger(b.validFrom)&&Number.isSafeInteger(b.validUntil)&&b.validUntil>b.validFrom,'Thời hạn không hợp lệ.');
  const id=randomUUID(),credentialId=randomUUID();
  return change(uid,'FP_ENROLL_REQUESTED',{userId:b.userId,deviceId:b.deviceId},s=>{
   const user=s.users[b.userId];assert(user,'Người dùng không tồn tại.',404);assert(allowedFactorsFor(user).includes('FINGERPRINT'),`Chính sách của ${b.userId} không cho phép đăng ký vân tay.`,409);
   assert(!Object.values(s.commands).some(c=>c.userId===b.userId&&c.deviceId===b.deviceId&&c.type==='ENROLL_FINGERPRINT'&&activeCommand(c)),'Đã có yêu cầu đăng ký vân tay đang xử lý.',409);
   s.commands[id]={commandId:id,nonce:id,requiredConfigVersion:s.version,credentialId,userId:b.userId,deviceId:b.deviceId,type:'ENROLL_FINGERPRINT',state:'PENDING',requester:uid,createdAt:now(),expiresAt:now()+300000,validFrom:b.validFrom,validUntil:b.validUntil};
  },false);
 }
 if(path==='/api/fingerprint/delete'){
  assert(key(b.id),'Mã thông tin xác thực không hợp lệ.');const id=randomUUID();
  return change(uid,'FP_DELETE_REQUESTED',{credentialId:b.id},s=>{
   const c=s.credentials[b.id];assert(c&&c.type==='FINGERPRINT','Thông tin vân tay không tồn tại.');
   assert(c.templateDeleted!==true,'Mẫu vân tay đã được xóa trên mô-đun.',409);
   assert(!Object.values(s.commands).some(x=>x.credentialId===b.id&&x.type==='DELETE_FINGERPRINT'&&activeCommand(x)),'Đã có lệnh xóa mẫu đang chờ.',409);
   c.state='REVOKED';c.updatedAt=now();
   s.commands[id]={commandId:id,nonce:id,requiredConfigVersion:(s.version||0)+1,credentialId:b.id,userId:c.userId,deviceId:c.deviceId,templateId:c.templateId,type:'DELETE_FINGERPRINT',state:'PENDING',requester:uid,createdAt:now(),expiresAt:now()+300000};
  });
 }
 if(path==='/api/remote-unlock'){
  assert(key(b.deviceId),'Mã thiết bị không hợp lệ.');const id=randomUUID();
  const result=await change(uid,'REMOTE_UNLOCK_REQUESTED',{deviceId:b.deviceId,commandId:id},s=>{
   assert(fresh(s.deviceStatus[b.deviceId]),'Thiết bị ngoại tuyến hoặc chưa kết nối.',409);
   assert(s.deviceStatus[b.deviceId].systemState==='LOCKED'&&s.deviceStatus[b.deviceId].doorState==='CLOSED'&&s.deviceStatus[b.deviceId].lockState==='LOCKED','Trạng thái thiết bị không cho phép mở từ xa.',409);
   assert(!Object.values(s.commands).some(c=>c.deviceId===b.deviceId&&c.type==='REMOTE_UNLOCK'&&activeCommand(c)),'Đã có lệnh mở từ xa đang chờ hoặc thiết bị đang xử lý.',409);
   s.commands[id]={commandId:id,nonce:id,requiredConfigVersion:s.version,deviceId:b.deviceId,type:'REMOTE_UNLOCK',requester:uid,createdAt:now(),expiresAt:now()+15000,state:'PENDING'};
  },false);
  return {...result,commandId:id};
 }
 throw fail('API không tồn tại.',404);
}
const files={'/':'public/index.html','/app.js':'public/app.js','/style.css':'public/style.css','/domain.mjs':'domain.mjs'};
const requestHandler=async(req,res)=>{
 res.setHeader('X-Content-Type-Options','nosniff');res.setHeader('Cache-Control','no-store');
 let path='';
 try{
  path=new URL(req.url,'http://localhost').pathname;
  if(path.startsWith('/api/')){
   const result=await api(req,path);res.setHeader('Content-Type','application/json');res.end(JSON.stringify(result));return;
  }
  assert(req.method==='GET'&&files[path],'Không tìm thấy.',404);
  res.setHeader('Content-Type',(path.endsWith('.js')||path.endsWith('.mjs'))?'text/javascript; charset=utf-8':path.endsWith('.css')?'text/css; charset=utf-8':'text/html; charset=utf-8');
  res.end(await readFile(new URL(files[path],import.meta.url)));
 }catch(e){if(path==='/api/device/events')console.error(`DEVICE_EVENTS_REJECTED status=${e.status||500}: ${e.message}`);res.statusCode=e.status||500;res.setHeader('Content-Type','application/json');res.end(JSON.stringify({error:e.status?e.message:'Lỗi máy chủ. Kiểm tra cấu hình Firebase và kết nối.'}));}
};
const localTls=process.env.LOCAL_TLS==='1';
const server=localTls
 ? https.createServer({
    cert: await readFile('C:/SmartLock-Secrets/tls/server.pem'),
    key: await readFile('C:/SmartLock-Secrets/tls/server-key.pem')
   },requestHandler)
 : http.createServer(requestHandler);
server.requestTimeout=30000;
const listenPort=Number(process.env.PORT)||(localTls?3001:8080);
const listenHost=process.env.HOST||'0.0.0.0';
server.listen(
  listenPort,
  listenHost,
  () => console.log(`SmartLock listening on ${listenHost}:${listenPort}; dashboard: ${localTls?'https':'http'}://localhost:${listenPort}`)
);
