import {readiness,settingsOf,commandState,isAlarm,fingerprintDeletionState,credentialSyncState} from '/domain.mjs';
import {initializeApp} from 'https://www.gstatic.com/firebasejs/10.12.2/firebase-app.js';
import {getAuth,onAuthStateChanged,signInWithEmailAndPassword,signOut,setPersistence,browserSessionPersistence} from 'https://www.gstatic.com/firebasejs/10.12.2/firebase-auth.js';
import {getDatabase,ref,onValue} from 'https://www.gstatic.com/firebasejs/10.12.2/firebase-database.js';
const app=initializeApp({apiKey:'AIzaSyBbYavbxzeNiKjQei23UWKMFPsRXAiVHuc',authDomain:'smartlock-doan2.firebaseapp.com',databaseURL:'https://smartlock-doan2-default-rtdb.asia-southeast1.firebasedatabase.app',projectId:'smartlock-doan2',appId:'1:359297473386:web:05c7901441ef10d66b2313'});
const auth=getAuth(app),db=getDatabase(app),$=id=>document.getElementById(id);
let model=null,accountStop=null,poll=null,pollInterval=0,generation=0,admin=false,allowed=false,editing=null,busy=false,currentView='overview',validityEditing=null,accountEditing=null,settingsDirty=false,settingsBaseVersion=0,lastLoaded=0,accessRevision=0,selectedCredentialUser=null,selectedLogTab='access',remoteUnlockTrack=null,remoteUnlockBusy=false;
function message(text,error=false){$('message').textContent=text;$('message').className=error?'error':'ok';}
async function api(path,data){if(!auth.currentUser||!allowed)throw new Error('Chưa xác minh quyền quản trị viên.');const token=await auth.currentUser.getIdToken();const r=await fetch(path,{method:data?'POST':'GET',headers:{Authorization:`Bearer ${token}`,...(data?{'Content-Type':'application/json'}:{})},...(data?{body:JSON.stringify(data)}:{})});const b=await r.json();if(!r.ok)throw new Error(b.error||'Lỗi máy chủ');return b;}
function schedulePoll(ms){if(poll&&pollInterval===ms)return;if(poll)clearInterval(poll);pollInterval=ms;poll=setInterval(()=>{if(!busy)load().catch(e=>message(`Chưa cập nhật được dữ liệu: ${e.message}`,true));},ms);}
async function load(){const g=generation,r=accessRevision;const result=await api('/api/model');if(g!==generation||r!==accessRevision||!allowed)return;model=result;admin=result.session.role==='Administrator';lastLoaded=Date.now();render();const tracked=remoteUnlockTrack?.commandId?model.commands?.[remoteUnlockTrack.commandId]:null;const state=tracked?commandState(tracked):'';if(poll)schedulePoll(['PENDING','CLAIMED'].includes(state)?1000:5000);}
function renderRemoteUnlockStatus(){const box=$('remoteUnlockStatus');if(!box)return;if(!remoteUnlockTrack){box.hidden=true;return;}box.hidden=false;box.replaceChildren();let tone='info',title='Đang gửi yêu cầu…',detail='Đang tạo lệnh trên backend.';const c=remoteUnlockTrack.commandId?model?.commands?.[remoteUnlockTrack.commandId]:null;
 if(remoteUnlockTrack.error){tone='danger';title='Không gửi được lệnh';detail=remoteUnlockTrack.error;}
 else if(remoteUnlockTrack.commandId&&!c){tone='warning';title='Đã gửi lệnh';detail='Đang chờ cập nhật trạng thái từ backend.';}
 else if(c){const state=commandState(c);if(state==='PENDING'){tone='info';title='Đã gửi — đang chờ tủ nhận lệnh';detail=`Thiết bị ${c.deviceId} chưa xác nhận đã nhận lệnh. Lệnh hết hạn lúc ${date(c.expiresAt)}.`;}else if(state==='CLAIMED'){tone='warning';title='Tủ đã nhận — đang thực hiện';detail=`Thiết bị ${c.deviceId} đã nhận lệnh lúc ${date(c.claimedAt)}; đang chờ kết quả từ firmware.`;}else if(state==='EXECUTED'){tone='success';title='Tủ báo thực hiện thành công';detail='ESP32 báo đã thực hiện lệnh. Hệ thống hiện chưa có cảm biến chốt để xác nhận trạng thái cơ khí của khóa.';}else if(state==='FAILED'){tone='danger';title='Tủ báo thực hiện thất bại';detail=`Lý do: ${friendly(c.reason||'UNKNOWN')}.`;}else if(state==='EXPIRED'){tone='danger';title='Lệnh đã hết hạn';detail='Tủ chưa nhận lệnh trong thời hạn 15 giây; không tự gửi lại.';}else if(state==='CANCELLED'){tone='warning';title='Lệnh đã bị hủy';detail='Lệnh không còn được thực hiện.';}else{tone='warning';title=`Trạng thái lệnh: ${friendly(state)}`;detail=`Thiết bị ${c.deviceId}.`;}}
 box.className=`remote-command-status remote-${tone}`;const heading=document.createElement('strong');heading.textContent=title;const body=document.createElement('p');body.textContent=detail;box.append(heading,body);
}
async function task(fn,success='Đã lưu vào Firebase. Xem trạng thái đồng bộ trong từng khung thông tin xác thực để biết thiết bị đã áp dụng hay chưa.'){if(busy)throw new Error('Đang xử lý; vui lòng chờ.');busy=true;try{const result=await fn();await load();message(typeof success==='function'?success(result):success);}finally{busy=false;}}
function button(text,fn,tone="primary"){const b=document.createElement('button');b.type='button';b.className=`btn-${tone}`;b.textContent=text;b.onclick=async()=>{b.disabled=true;try{await fn();}catch(e){message(e.message,true);}finally{b.disabled=false;}};return b;}
function line(parent,text){const p=document.createElement('p');p.textContent=text;parent.append(p);}
function entry(parent,title){const d=document.createElement('article');d.className='entry';const h=document.createElement('strong');h.textContent=title;d.append(h);parent.append(d);return d;}
const local=t=>new Date(t+7*3600000).toISOString().slice(0,16);
const vnEpoch=value=>Date.parse(`${value}+07:00`);
const date=t=>!t?'Chưa xác định thời gian':new Date(t).toLocaleString('vi-VN',{timeZone:'Asia/Ho_Chi_Minh'});
const minutes=s=>{const [h,m]=s.split(':').map(Number);return h*60+m;};
const clock=m=>`${String(Math.floor(m/60)).padStart(2,'0')}:${String(m%60).padStart(2,'0')}`;
function dataOf(form){return Object.fromEntries(new FormData(form));}
const factorTypes=['FINGERPRINT','RFID','PIN'];
function userFactors(u){return u.policy==='TWO_FACTOR'?(u.factorPair==='RFID_PIN'?['RFID','PIN']:['FINGERPRINT','PIN']):(Array.isArray(u.allowedFactors)?u.allowedFactors:factorTypes);}
function selectedUser(id){return model?.users?.[id]||Object.values(model?.users||{}).find(u=>u.id===id);}
function dates(b){return {...b,validFrom:vnEpoch(b.validFrom),validUntil:vnEpoch(b.validUntil)};}
function setDates(form){const a=new Date(),b=new Date(a);b.setFullYear(b.getFullYear()+1);form.elements.validFrom.value=local(a.getTime());form.elements.validUntil.value=local(b.getTime());}
function resetUser(){editing=null;$('userForm').reset();$('userForm').elements.id.disabled=false;$('userTitle').textContent='Tạo người dùng';document.querySelectorAll('#weekdays input').forEach(x=>x.checked=true);document.querySelectorAll('#allowedFactors input').forEach(x=>x.checked=true);setDates($('userForm'));syncPolicyFields();syncWholeDay();}
function edit(u){editing={id:u.id,version:u.version};const f=$('userForm');for(const k of ['id','name','role','policy','factorPair'])f.elements[k].value=u[k];f.elements.id.disabled=true;f.elements.enabled.checked=u.enabled;document.querySelectorAll('#allowedFactors input').forEach(x=>x.checked=userFactors(u).includes(x.value));f.elements.validFrom.value=local(u.validFrom);f.elements.validUntil.value=local(u.validUntil);f.elements.wholeDay.checked=u.schedule.startMinute===0&&u.schedule.endMinute===1440;f.elements.untilMidnight.checked=u.schedule.endMinute===1440;f.elements.startTime.value=clock(u.schedule.startMinute);f.elements.endTime.value=clock(Math.min(u.schedule.endMinute,1439));document.querySelectorAll('#weekdays input').forEach(x=>x.checked=Boolean(u.schedule.daysMask&(1<<Number(x.value))));$('userTitle').textContent=`Sửa ${u.id}`;syncPolicyFields();syncWholeDay();f.scrollIntoView({behavior:'smooth'});}
function table(parent,headers,rows){parent.replaceChildren();if(!rows.length){parent.textContent='Chưa có dữ liệu.';return;}const wrap=document.createElement('div');wrap.className='tablewrap';const t=document.createElement('table'),head=document.createElement('tr');for(const h of headers){const th=document.createElement('th');th.textContent=h;head.append(th);}const thead=document.createElement('thead');thead.append(head);t.append(thead);const body=document.createElement('tbody');for(const row of rows){const tr=document.createElement('tr');for(const value of row){const td=document.createElement('td');if(value&&typeof value==='object'&&'tone' in value)td.append(badge(value.text,value.tone));else if(value?.nodeType)td.append(value);else td.textContent=value??'';tr.append(td);}body.append(tr);}t.append(body);wrap.append(t);parent.append(wrap);}

const labels={LEGACY_REASON_MISSING:'Sự kiện cũ không có lý do chi tiết',FINGERPRINT_ALREADY_REGISTERED:'Ngón tay đã có trong hệ thống; dùng bản ghi cũ hoặc kích hoạt lại',FINGERPRINT_ORPHAN_EXISTS:'Ngón tay khớp mẫu dư trong cảm biến; cần xử lý mẫu dư trước khi đăng ký',FINGERPRINT_SEARCH_FAILED:'Không kiểm tra được mẫu trùng; chưa lưu mẫu mới',TEMPLATE_DELETE_VERIFY_FAILED:'Chưa xác nhận ô mẫu đã trống; cần thử xóa lại',FINGERPRINT_NOT_LINKED:'Mẫu vân tay chưa liên kết trong cấu hình thiết bị',DEVICE_RESTART_BEFORE_RESULT:'Phiên thiết bị đã gián đoạn trước khi ghi nhận kết quả; cần đăng ký lại',DEVICE_RESTART:'Thiết bị khởi động lại',DOOR_OPEN_AT_BOOT:'Cửa mở lúc khởi động; chưa có phiên được xác nhận',ACCESS_UNUSED:'Phiên cấp quyền không được sử dụng',NETWORK_LOST:'Mất mạng',NETWORK_RECOVERED:'Mạng đã phục hồi',BACKEND_UNAVAILABLE:'Backend chưa kết nối',CLOUD_DISABLED:'Chưa bật đồng bộ',CONFIG_APPLIED:'Đã áp dụng cấu hình',AUTHORIZED:'Đã kiểm tra quyền truy cập',DOOR_OPEN:'Cửa mở',DOOR_CLOSED:'Cửa đóng',DOOR_CLOSED_RELOCK:'Ngắt đầu ra sau khi cửa đóng',UNLOCK_UNUSED:'Hết thời gian chờ mở cửa',TIME_UNTRUSTED:'Chưa có thời gian đáng tin cậy',LOCK_DRIVER_NOT_READY:'Chưa bật điều khiển khóa',TEMPLATE_ENROLLED:'Đã lấy và lưu mẫu vân tay',TEMPLATE_DELETED:'Đã xóa mẫu vân tay',AS608_UNAVAILABLE:'Chưa kết nối AS608',STORAGE_ERROR:'Lỗi lưu trữ cục bộ',SYNCED:'Thời gian đã đồng bộ',RECONSTRUCTED:'Thời gian dựng từ mốc cùng phiên khởi động',UNTRUSTED:'Chưa xác định thời gian tuyệt đối',ACCOUNT_SAVED:'Cấp/cập nhật tài khoản web',ACCOUNT_DELETED:'Xóa tài khoản web',SETTINGS_SAVED:'Lưu thông số hệ thống',CREDENTIAL_VALIDITY_SAVED:'Sửa thời hạn xác thực',COMMAND_CANCELLED:'Hủy lệnh đang chờ',ALERT_ACKNOWLEDGED:'Xác nhận đã xem cảnh báo',CANCELLED:'Đã hủy',UNKNOWN:'Chưa rõ',SYSTEM:'Hệ thống','FINGERPRINT+PIN':'Vân tay + PIN','RFID+PIN':'RFID + PIN',REMOTE:'Mở khóa từ xa',FORCED_OPEN:'Cửa mở trái phép',DOOR_FORCED_OPEN:'Cửa mở trái phép',DOOR_HELD_OPEN:'Cửa mở quá lâu',HELD_OPEN:'Cửa mở quá lâu',TAMPER:'Can thiệp thiết bị',LOCKOUT_STARTED:'Bắt đầu tạm khóa xác thực',SINGLE_FACTOR_OK:'Xác thực một yếu tố thành công',TWO_FACTOR_OK:'Xác thực hai yếu tố thành công',INVALID_PIN:'PIN không đúng',UNKNOWN_RFID:'Thẻ chưa đăng ký',UNKNOWN_FINGERPRINT:'Vân tay chưa đăng ký',USER_DISABLED:'Người dùng đã vô hiệu hóa',AUTH_TIMEOUT:'Hết thời gian xác thực',FACTOR_USER_MISMATCH:'Hai yếu tố thuộc hai người dùng khác nhau',OUTSIDE_SCHEDULE:'Ngoài lịch truy cập',OK:'Thành công',CREDENTIAL_DELETE:'Xóa thông tin xác thực',IMPORT_USERS:'Nhập người dùng từ bản cũ',DEVICE_COMMAND_RESULT:'Thiết bị báo kết quả thực hiện lệnh',REMOTE_UNLOCK:'Mở khóa từ xa',ENROLL_FINGERPRINT:'Đăng ký vân tay',DELETE_FINGERPRINT:'Xóa mẫu vân tay',SINGLE_FACTOR:'Một yếu tố',TWO_FACTOR:'Hai yếu tố',NONE:'Không áp dụng',RFID_PIN:'RFID + PIN',FINGERPRINT_PIN:'Vân tay + PIN',FINGERPRINT:'Vân tay',ACTIVE:'Đã kích hoạt',ENROLLED:'Đã đăng ký — chờ kích hoạt',REVOKED:'Đã thu hồi',PENDING:'Đang chờ',CLAIMED:'Thiết bị đã nhận',EXECUTED:'Đã thực hiện',FAILED:'Thất bại',EXPIRED:'Đã hết hạn',GRANTED:'Cho phép',DENIED:'Từ chối',ONLINE:'Trực tuyến',OFFLINE:'Ngoại tuyến',CLOSED:'Đóng',OPEN:'Mở',LOCKED:'Đã ngắt đầu ra',UNLOCKED:'Đang cấp đầu ra',ALARM:'Cảnh báo',LOCKOUT:'Tạm khóa xác thực',USER_SAVED:'Lưu người dùng',USER_DELETED:'Xóa người dùng',CREDENTIAL_ENROLLED:'Đăng ký thông tin xác thực',CREDENTIAL_ACTIVE:'Kích hoạt thông tin xác thực',CREDENTIAL_REVOKED:'Thu hồi thông tin xác thực',CREDENTIAL_DELETED:'Xóa thông tin xác thực',FP_ENROLL_REQUESTED:'Yêu cầu đăng ký vân tay',FP_DELETE_REQUESTED:'Yêu cầu xóa mẫu vân tay',REMOTE_UNLOCK_REQUESTED:'Yêu cầu mở khóa từ xa',UNLOCK:'Mở khóa',FP_ENROLL:'Đăng ký vân tay',FP_DELETE:'Xóa mẫu vân tay',Administrator:'Quản trị viên',User:'Người dùng'};
const friendly=value=>labels[value]||value||'—';
const toneOf=value=>['ACTIVE','GRANTED','ONLINE','EXECUTED','CLOSED','LOCKED'].includes(value)?'success':['REVOKED','DENIED','OFFLINE','FAILED','ALARM','LOCKOUT','EXPIRED'].includes(value)?'danger':'warning';
function badge(text,tone){const b=document.createElement('span');b.className=`badge badge-${tone}`;b.textContent=text;return b;}
const status=value=>({text:friendly(value),tone:toneOf(value)});
const dayNames=['Chủ nhật','Thứ Hai','Thứ Ba','Thứ Tư','Thứ Năm','Thứ Sáu','Thứ Bảy'];
function scheduleText(schedule){if(!schedule)return 'Chưa có lịch truy cập';const mask=Number(schedule.daysMask),days=mask===127?'Hằng ngày':mask===62?'Thứ Hai – Thứ Sáu':mask===65?'Thứ Bảy và Chủ nhật':[1,2,3,4,5,6,0].filter(i=>mask&(1<<i)).map(i=>dayNames[i]).join(', ')||'Không có ngày được phép';const time=schedule.startMinute===0&&schedule.endMinute===1440?'Cả ngày':`${clock(schedule.startMinute)} – ${clock(schedule.endMinute)}`;return `${days} · ${time} (giờ Việt Nam)`;}
function auditDetails(details){if(!details)return '—';const keys={accountUid:'UID tài khoản',role:'Vai trò',authTimeoutSeconds:'Chờ yếu tố thứ hai (giây)',unlockSeconds:'Thời gian mở khóa (giây)',maxFailedAttempts:'Giới hạn lần sai',lockoutSeconds:'Thời gian tạm khóa (giây)',doorHeldOpenSeconds:'Ngưỡng cửa mở lâu (giây)',userId:'Người dùng',id:'Mã',credentialId:'Mã xác thực',type:'Loại',state:'Trạng thái',deviceId:'Thiết bị',templateId:'Mẫu vân tay',enabled:'Quyền truy cập',version:'Phiên bản',commandId:'Mã lệnh',policy:'Chế độ',factorPair:'Cặp yếu tố',action:'Thao tác'};return Object.entries(details).map(([k,v])=>`${keys[k]||k}: ${typeof v==='boolean'?(v?'Đã bật':'Đã tắt'):typeof v==='object'?JSON.stringify(v):friendly(v)}`).join(' · ');}

const doorLifecycleReasons=new Set(['DOOR_OPEN','DOOR_CLOSED','DOOR_CLOSED_RELOCK','ACCESS_UNUSED','UNLOCK_UNUSED']);
function eventOrder(a,b){return (a.timestamp-b.timestamp)||String(a.eventId||'').localeCompare(String(b.eventId||''),'en',{numeric:true});}
function groupAccessEvents(events){
 const groups=[],systemEvents=[],activeSessions=new Map(),latestDenied=new Map(),pendingAuth=new Map(),pendingDoorOpen=new Map();
 const key=e=>`${e.deviceId||''}/${e.userId||'—'}`,deviceKey=e=>String(e.deviceId||'');
 for(const e of [...events].sort(eventOrder)){
  const k=key(e),reason=String(e.reason||'');
  const orphanDoorOpen=pendingDoorOpen.get(deviceKey(e));
  if(orphanDoorOpen&&!(e.result==='ALARM'&&reason==='FORCED_OPEN'&&e.timestamp>=orphanDoorOpen.timestamp&&e.timestamp-orphanDoorOpen.timestamp<=10000)){systemEvents.push(orphanDoorOpen);pendingDoorOpen.delete(deviceKey(e));}
  if(e.result==='INFO'){
   if(reason==='AUTHORIZED'){pendingAuth.set(k,e);continue;}
   const session=activeSessions.get(deviceKey(e));
   if(doorLifecycleReasons.has(reason)&&session&&e.timestamp>=session.primary.timestamp&&(!e.userId||e.userId===session.primary.userId)){
    session.events.push(e);
    if(reason==='DOOR_CLOSED_RELOCK'||reason==='UNLOCK_UNUSED'||reason==='ACCESS_UNUSED')activeSessions.delete(deviceKey(e));
    continue;
   }
   if(reason==='DOOR_OPEN'){pendingDoorOpen.set(deviceKey(e),e);continue;}
   systemEvents.push(e);continue;
  }
  if(e.result==='GRANTED'||e.result==='DENIED'){
   const group={primary:e,events:[]},authorization=pendingAuth.get(k);
   if(authorization&&e.timestamp>=authorization.timestamp&&e.timestamp-authorization.timestamp<=10000)group.events.push(authorization);
   pendingAuth.delete(k);groups.push(group);
   if(e.result==='GRANTED'){activeSessions.set(deviceKey(e),group);latestDenied.delete(k);}else latestDenied.set(k,group);
   continue;
  }
  if(e.result==='ALARM'||isAlarm(e)){
   if(reason==='FORCED_OPEN'&&orphanDoorOpen&&e.timestamp>=orphanDoorOpen.timestamp&&e.timestamp-orphanDoorOpen.timestamp<=10000){groups.push({primary:e,events:[orphanDoorOpen],alert:true});pendingDoorOpen.delete(deviceKey(e));continue;}
   if(reason==='DOOR_HELD_OPEN'){
    const session=activeSessions.get(deviceKey(e));if(session&&e.timestamp>=session.primary.timestamp&&(!e.userId||e.userId===session.primary.userId)){session.events.push(e);session.alert=true;continue;}
   }
   if(reason==='LOCKOUT_STARTED'){
    const attempt=latestDenied.get(k);if(attempt&&e.timestamp>=attempt.primary.timestamp&&e.timestamp-attempt.primary.timestamp<=10000){attempt.events.push(e);attempt.alert=true;continue;}
   }
   groups.push({primary:e,events:[],alert:true});continue;
  }
  systemEvents.push(e);
 }
 systemEvents.push(...pendingDoorOpen.values());
 groups.sort((a,b)=>eventOrder(b.primary,a.primary));systemEvents.sort((a,b)=>eventOrder(b,a));
 return {groups,systemEvents};
}
function flowLabel(e){if(e.reason==='AUTHORIZED')return 'Đã xác thực';if(e.result==='GRANTED')return 'Được phép';if(e.result==='DENIED')return 'Từ chối';if(e.reason==='DOOR_OPEN')return 'Cửa mở';if(e.reason==='DOOR_CLOSED')return 'Cửa đóng';if(e.reason==='DOOR_CLOSED_RELOCK')return 'Đã khóa lại';if(e.reason==='ACCESS_UNUSED'||e.reason==='UNLOCK_UNUSED')return 'Không sử dụng quyền mở';if(e.reason==='DOOR_HELD_OPEN')return 'Cửa mở quá lâu';if(e.reason==='LOCKOUT_STARTED')return 'Bắt đầu khóa tạm';return friendly(e.reason||e.result);}
function sessionTitle(e){if(e.result==='GRANTED')return 'Truy cập được cho phép';if(e.result==='DENIED')return 'Xác thực bị từ chối';if(e.reason==='FORCED_OPEN')return 'Cảnh báo: cửa mở cưỡng bức';if(e.reason==='DOOR_HELD_OPEN')return 'Cảnh báo: cửa mở quá lâu';if(e.reason==='LOCKOUT_STARTED')return 'Cảnh báo: bắt đầu khóa tạm';return `Cảnh báo an ninh · ${friendly(e.reason||e.result)}`;}
function renderSessionCard(parent,group){
 const e=group.primary,d=entry(parent,sessionTitle(e));d.classList.add('session-card',e.result==='GRANTED'?'session-granted':e.result==='DENIED'?'session-denied':'session-alert');
 const meta=document.createElement('p');meta.className='status-row';meta.append(badge(date(e.timestamp),'info'),badge(e.deviceId||'—','info'),badge(e.userId||'Không xác định',e.userId?'info':'warning'));d.append(meta);
 line(d,`Phương thức: ${friendly(e.method)} · Kết quả: ${friendly(e.reason||e.result)}`);
 const flow=document.createElement('p');flow.className='session-flow';for(const item of [...group.events,e].sort(eventOrder))flow.append(badge(flowLabel(item),item.result==='GRANTED'?'success':item.result==='DENIED'||item.result==='ALARM'?'danger':'info'));d.append(flow);
 if(group.alert&&e.result==='DENIED')line(d,'Cảnh báo: hệ thống đã kích hoạt khóa tạm sau lần xác thực sai.');
 if(group.events.length){const details=document.createElement('details'),summary=document.createElement('summary'),list=document.createElement('ol');details.className='session-details';summary.textContent=`Diễn biến phiên (${group.events.length+1} sự kiện)`;list.className='session-event-list';for(const item of [...group.events,e].sort(eventOrder)){const li=document.createElement('li');li.textContent=`${date(item.timestamp)} · ${friendly(item.method)} · ${friendly(item.result)} · ${friendly(item.reason||item.result)} · Cửa ${friendly(item.doorState)}`;list.append(li);}details.append(summary,list);d.append(details);}
}
function setLogTab(tab){if(tab==='admin'&&!admin)tab='access';selectedLogTab=tab;$('accessLogPanel').hidden=tab!=='access';$('adminLogPanel').hidden=tab!=='admin';$('showAccessLog').classList.toggle('active',tab==='access');$('showAdminLog').classList.toggle('active',tab==='admin');$('showAccessLog').setAttribute('aria-selected',String(tab==='access'));$('showAdminLog').setAttribute('aria-selected',String(tab==='admin'));}
function renderLogs(){
 if(!model)return;const f=dataOf($('filterForm')),from=f.from?vnEpoch(f.from):0,until=f.until?vnEpoch(f.until):Infinity;
 const events=allEvents().filter(e=>e.timestamp>=from&&e.timestamp<=until&&(!f.userId||e.userId===f.userId)&&(!f.method||e.method===f.method)&&(!f.result||e.result===f.result)&&(!f.deviceId||e.deviceId===f.deviceId));
 const {groups,systemEvents}=groupAccessEvents(events),granted=groups.filter(g=>g.primary.result==='GRANTED').length,denied=groups.filter(g=>g.primary.result==='DENIED').length,alerts=groups.filter(g=>g.primary.result==='ALARM'||g.alert).length;
 $('logSummary').replaceChildren();for(const [label,count,tone] of [['Phiên được cho phép',granted,'success'],['Phiên bị từ chối',denied,'danger'],['Cảnh báo an ninh',alerts,'danger']]){const card=document.createElement('div');card.className=`summary-card ${tone==='danger'&&count?'danger':''}`;const value=document.createElement('strong');value.textContent=count;card.append(value,document.createTextNode(label));$('logSummary').append(card);}
 $('accessLog').replaceChildren();if(!groups.length)line($('accessLog'),'Không có phiên truy cập hoặc cảnh báo khớp bộ lọc.');else for(const group of groups)renderSessionCard($('accessLog'),group);
 const panel=$('systemLogPanel');panel.hidden=!$('includeInfo').checked;panel.open=$('includeInfo').checked;$('systemLogTitle').textContent=`Sự kiện hệ thống và thông tin (${systemEvents.length})`;
 table($('systemLog'),['Thời gian Việt Nam','Thiết bị','Người dùng','Sự kiện','Trạng thái cửa','Mạng'],systemEvents.map(e=>[date(e.timestamp),e.deviceId,e.userId||'—',friendly(e.reason||e.result),friendly(e.doorState),friendly(e.networkState)]));
 const audit=Object.values(model.audit||{}).filter(e=>e.timestamp>=from&&e.timestamp<=until&&(!f.userId||e.details?.userId===f.userId)&&(!f.deviceId||(e.details?.deviceId||e.deviceId)===f.deviceId)).sort((a,b)=>b.timestamp-a.timestamp);table($('auditLog'),['Thời gian Việt Nam','Người thực hiện (UID)','Thao tác','Chi tiết'],audit.map(e=>[date(e.timestamp),e.actor,friendly(e.type),auditDetails(e.details)]));setLogTab(selectedLogTab);
}
function render(){
 if(!model)return;document.querySelectorAll('.adminOnly').forEach(el=>el.hidden=!admin);$('validityForm').hidden=!admin||!validityEditing;
 $('version').textContent=model.version;$('userList').replaceChildren();
 const users=Object.values(model.users||{}).sort((a,b)=>a.id.localeCompare(b.id));
 document.querySelectorAll('.userSelect').forEach(select=>{const old=select.value;select.replaceChildren();if(select.dataset.empty){const option=document.createElement('option');option.value='';option.textContent=select.dataset.empty;select.append(option);}for(const u of users){const o=document.createElement('option');o.value=u.id;o.textContent=`${u.id} — ${u.name}`;select.append(o);}if(users.some(u=>u.id===old))select.value=old;});
 if(!users.length)$('userList').textContent='Chưa có người dùng.';
 const userQuery=$('userSearch').value.trim().toLocaleLowerCase('vi');
 for(const u of users){if(userQuery&&!`${u.id} ${u.name} ${u.role}`.toLocaleLowerCase('vi').includes(userQuery))continue;const d=entry($('userList'),`${u.id} — ${u.name}`);d.classList.add(u.enabled?'entry-enabled':'entry-disabled');const info=document.createElement('p');info.className='status-row';info.append(badge(u.enabled?'Được phép truy cập':'Đã vô hiệu hóa',u.enabled?'success':'danger'),badge(friendly(u.policy),'info'));if(u.policy==='TWO_FACTOR')info.append(badge(friendly(u.factorPair),'info'));d.append(info);line(d,`Phương thức được phép: ${userFactors(u).map(friendly).join(', ')}`);line(d,`Phiên bản ${u.version} · Vai trò: ${friendly(u.role)}`);line(d,`Hiệu lực: ${date(u.validFrom)} → ${date(u.validUntil)}`);line(d,`Lịch truy cập: ${scheduleText(u.schedule)}`);if(admin)d.append(button('Sửa',()=>edit(u),'secondary'),button(u.enabled?'Vô hiệu hóa':'Cấp quyền truy cập',()=>task(()=>api('/api/user/save',{...u,enabled:!u.enabled,expectedVersion:u.version})),u.enabled?'danger':'success'),button('Xóa',async()=>{if(confirm(`Xóa ${u.id}? Cần xóa thông tin xác thực trước.`))await task(()=>api('/api/user/delete',{id:u.id,expectedVersion:u.version}));},'danger'));}
 $('credentialList').replaceChildren();$('credentialUserPicker').replaceChildren();
 const credentials=Object.values(model.credentials||{}),credentialQuery=$('credentialSearch').value.trim().toLocaleLowerCase('vi');
 if(selectedCredentialUser&&!users.some(u=>u.id===selectedCredentialUser))selectedCredentialUser=null;
 $('credentialSearchBox').hidden=Boolean(selectedCredentialUser);$('credentialUserPicker').hidden=Boolean(selectedCredentialUser);$('credentialProfile').hidden=!selectedCredentialUser;
 if(selectedCredentialUser){const u=selectedUser(selectedCredentialUser);$('credentialProfileTitle').textContent=`${u.id} — ${u.name} · ${credentials.filter(c=>c.userId===u.id).length} mục xác thực`;
 }else for(const u of users){if(credentialQuery&&!`${u.id} ${u.name}`.toLocaleLowerCase('vi').includes(credentialQuery))continue;const card=button(`${u.id} — ${u.name} · ${credentials.filter(c=>c.userId===u.id).length} mục`,()=>{selectedCredentialUser=u.id;render();},'secondary');card.classList.add('credential-user-card');$('credentialUserPicker').append(card);}
 for(const c of credentials){
  if(c.userId!==selectedCredentialUser)continue;const owner=selectedUser(c.userId),d=entry($('credentialList'),`${c.userId} — ${owner?.name||'Người dùng'} · ${friendly(c.type)}`);
  const searchText=`${c.userId} ${owner?.name||''} ${c.type} ${c.state} ${c.uid||''} ${c.templateId||''}`.toLocaleLowerCase('vi');if(!selectedCredentialUser&&credentialQuery&&!searchText.includes(credentialQuery))d.hidden=true;
  const fp=c.type==='FINGERPRINT',deletion=fp?fingerprintDeletionState(c.id,c,model.commands):'NONE';
  const stateLine=document.createElement('p');stateLine.append(badge(friendly(c.state),toneOf(c.state)));
  if(deletion==='PENDING')stateLine.append(badge('Đang chờ xóa trên mô-đun','warning'));
  if(deletion==='UNCERTAIN')stateLine.append(badge('Chưa xác nhận kết quả xóa','warning'));
  const now=model.serverTime||Date.now();
  if(now>=c.validUntil)stateLine.append(badge('Đã hết hạn','danger'));else if(now<c.validFrom)stateLine.append(badge('Chưa đến thời hạn','warning'));
  d.append(stateLine);
  line(d,c.uid?`UID thẻ: ${c.uid}`:fp?`Mẫu vân tay ${c.templateId} · Thiết bị ${c.deviceId}`:'PIN đã được xử lý bảo mật');
  line(d,`Hiệu lực: ${date(c.validFrom)} → ${date(c.validUntil)}`);
  if(admin){
   const sync=credentialSyncState(c,model);
   const syncLine=document.createElement('p');syncLine.className='status-row';
   syncLine.append(badge(sync.state==='SYNCED'?'Đã đồng bộ với thiết bị':sync.state==='WAITING'?'Đang chờ đồng bộ':'Ngoại tuyến — chờ đồng bộ',sync.state==='SYNCED'?'success':'warning'));
   d.append(syncLine);
   if(!sync.devices.length)line(d,'Chưa có thiết bị báo trạng thái; chưa thể xác nhận đồng bộ.');
   if(!c.deviceId)for(const device of sync.devices)line(d,`${device.deviceId}: ${device.state==='SYNCED'?'Đã đồng bộ':device.state==='WAITING'?'Đang chờ đồng bộ':'Ngoại tuyến — chờ đồng bộ'}${device.confirmedAt?' · Xác nhận: '+date(device.confirmedAt):''}`);
   if(sync.state==='SYNCED'){
    line(d,sync.confirmedAt?`Thiết bị xác nhận lúc: ${date(sync.confirmedAt)}`:'Thiết bị đã áp dụng; chưa có mốc xác nhận từ backend.');
    if(!sync.online)line(d,'Thiết bị hiện ngoại tuyến. Trạng thái trên là lần xác nhận gần nhất.');
   }else{
    line(d,sync.state==='WAITING'?'Đã lưu trên web, đang chờ thiết bị áp dụng. Chỉ sử dụng quyền mới sau khi có xác nhận đồng bộ.':'Thay đổi đã lưu trên web. Chờ thiết bị kết nối lại để đồng bộ.');
    if(c.state==='ACTIVE')line(d,'Chờ báo Đã đồng bộ trước khi thử quyền vừa kích hoạt.');
    else if(c.state==='REVOKED')line(d,'Quyền cũ có thể còn hiệu lực trên thiết bị cho đến khi đồng bộ xong.');
   }
  }
  if(!admin)continue;
  if((c.state!=='REVOKED'||fp)&&deletion==='NONE')d.append(button('Sửa thời hạn',()=>editValidity(c),'secondary'));
  if((c.state==='ENROLLED'||c.state==='REVOKED')&&deletion==='NONE')d.append(button(c.state==='REVOKED'?'Kích hoạt lại':'Kích hoạt',()=>task(()=>api('/api/credential/state',{id:c.id,action:'ACTIVE',expectedState:c.state})),'success'));
  if(c.state!=='REVOKED')d.append(button('Thu hồi',()=>task(()=>api('/api/credential/state',{id:c.id,action:'REVOKED',expectedState:c.state})),'danger'));
  if(fp&&deletion!=='DELETED'){
   if(deletion!=='PENDING')d.append(button('Xóa trên mô-đun',async()=>{
    if(confirm('Xóa mẫu vân tay khỏi mô-đun? Quyền sẽ bị thu hồi ngay. Khi thiết bị xác nhận xóa, bản ghi trên web cũng tự được xóa.'))await task(()=>api('/api/fingerprint/delete',{id:c.id}));
   },'danger'));
   line(d,'Thu hồi chỉ tạm ngừng quyền. Xóa trên mô-đun thành công sẽ tự dọn bản ghi liên kết.');
  }else if(c.state==='REVOKED')d.append(button(fp?'Dọn bản ghi đã xóa mẫu':'Xóa bản ghi',async()=>{
   if(confirm('Xóa thông tin xác thực đã thu hồi?'))await task(()=>api('/api/credential/state',{id:c.id,action:'DELETE',expectedState:c.state}));
  },'danger'));
 }
 if(selectedCredentialUser&&!credentials.some(c=>c.userId===selectedCredentialUser))$('credentialList').textContent='Người dùng này chưa có thông tin xác thực.';
 $('deviceList').replaceChildren();const statuses=Object.entries(model.deviceStatus||{});if(!statuses.length)$('deviceList').textContent='Chưa có thiết bị kết nối.';for(const [id,s]of statuses){const d=entry($('deviceList'),id);const online=Date.now()-s.lastSeen<15000;const stateLine=document.createElement('p');stateLine.append(badge(online?'Trực tuyến':'Ngoại tuyến',online?'success':'danger'));d.append(stateLine);line(d,`Cửa thực tế: ${friendly(s.doorState)} · Đầu ra mở khóa: ${s.lockOutput||s.lockState==='UNLOCKED'?'ĐANG CẤP':'NGẮT'} · Hệ thống: ${friendly(s.systemState)}`);line(d,`Chưa có cảm biến chốt; trạng thái đầu ra không xác nhận chốt đã gài. Phiên bản đã áp dụng: ${s.appliedVersion} · Lần kết nối cuối: ${date(s.lastSeen)}`);}
 const cmds=Object.values(model.commands||{}).sort((a,b)=>b.createdAt-a.createdAt);table($('commandList'),['ID','Thiết bị','Loại','Trạng thái','Tạo','Hết hạn','Kết quả / lý do','Thao tác'],cmds.map(c=>[c.commandId,c.deviceId,friendly(c.type),status(commandState(c)),date(c.createdAt),date(c.expiresAt),c.reason?friendly(c.reason):'—',commandState(c)==='PENDING'?button('Hủy lệnh',async()=>{if(confirm('Hủy lệnh đang chờ?'))await task(()=>api('/api/command/cancel',{id:c.commandId}));},'danger'):'—']));renderRemoteUnlockStatus();renderLogs();renderOverview();if(admin){renderAccounts();renderAlerts();renderFingerprintJobs();renderSettings();}syncPolicyFields();syncWholeDay();syncCredentialType();setView(currentView);
}
$('userSearch').oninput=()=>{if(model)render();};$('credentialSearch').oninput=()=>{if(model)render();};$('credentialBack').onclick=()=>{selectedCredentialUser=null;render();};$('showAccessLog').onclick=()=>setLogTab('access');$('showAdminLog').onclick=()=>setLogTab('admin');
for(const [i,name]of ['Chủ nhật','Thứ Hai','Thứ Ba','Thứ Tư','Thứ Năm','Thứ Sáu','Thứ Bảy'].entries()){const l=document.createElement('label');l.className='check';const c=document.createElement('input');c.type='checkbox';c.value=i;c.checked=true;l.append(c,document.createTextNode(name));$('weekdays').append(l);}
function syncPolicyFields(){const f=$('userForm'),single=f.elements.policy.value==='SINGLE_FACTOR',boxes=document.querySelectorAll('#allowedFactors input');f.elements.factorPair.disabled=single;$('allowedFactors').hidden=!single;for(const box of boxes)box.disabled=!single;if(single)f.elements.factorPair.value='NONE';else{if(f.elements.factorPair.value==='NONE')f.elements.factorPair.value='RFID_PIN';const required=userFactors({policy:'TWO_FACTOR',factorPair:f.elements.factorPair.value});for(const box of boxes)box.checked=required.includes(box.value);}}
$('userForm').onsubmit=async e=>{e.preventDefault();const f=e.currentTarget,b=dates(dataOf(f));b.id=editing?.id||b.id;b.expectedVersion=editing?.version??null;b.enabled=f.elements.enabled.checked;b.factorPair=b.policy==='SINGLE_FACTOR'?'NONE':b.factorPair;b.allowedFactors=b.policy==='SINGLE_FACTOR'?[...document.querySelectorAll('#allowedFactors input:checked')].map(x=>x.value):userFactors({policy:b.policy,factorPair:b.factorPair});if(!b.allowedFactors.length){message('Chọn ít nhất một phương thức xác thực được phép.',true);return;}b.schedule={timezone:'Asia/Ho_Chi_Minh',daysMask:[...document.querySelectorAll('#weekdays input:checked')].reduce((m,x)=>m|(1<<Number(x.value)),0),startMinute:f.elements.wholeDay.checked?0:minutes(b.startTime),endMinute:f.elements.wholeDay.checked||f.elements.untilMidnight.checked?1440:minutes(b.endTime)};try{await task(()=>api('/api/user/save',b));resetUser();}catch(x){message(x.message,true);}};
$('cancelUser').onclick=()=>{if(!busy)resetUser();};
$('credentialForm').elements.userId.onchange=syncCredentialType;
$('credentialForm').onsubmit=async e=>{e.preventDefault();const f=e.currentTarget,b=dates(dataOf(f)),u=selectedUser(b.userId);if(!u||!userFactors(u).includes(b.type)){message(`Phương thức ${friendly(b.type)} không được phép cho ${u?.id||'người dùng này'} theo chính sách đã chọn.`,true);return;}try{await task(()=>api('/api/credential/create',b));f.reset();setDates(f);syncCredentialType();}catch(x){message(x.message,true);}finally{f.elements.pin.value='';}};
$('fpForm').onsubmit=async e=>{e.preventDefault();const b=dates(dataOf(e.currentTarget)),u=selectedUser(b.userId);if(!u||!userFactors(u).includes('FINGERPRINT')){message(`Chính sách của ${u?.id||'người dùng này'} không cho phép đăng ký vân tay.`,true);return;}try{await task(()=>api('/api/fingerprint/enroll',b));}catch(x){message(x.message,true);}};
$('unlockForm').onsubmit=async e=>{e.preventDefault();if(remoteUnlockBusy)return;const form=e.currentTarget,submit=form.querySelector('button');remoteUnlockBusy=true;submit.disabled=true;remoteUnlockTrack={deviceId:form.elements.deviceId.value.trim()};renderRemoteUnlockStatus();try{const result=await api('/api/remote-unlock',{deviceId:remoteUnlockTrack.deviceId});remoteUnlockTrack.commandId=result.commandId;renderRemoteUnlockStatus();try{await load();}catch(x){message(`Đã gửi lệnh nhưng chưa tải được trạng thái mới: ${x.message}`,true);}}catch(x){remoteUnlockTrack={deviceId:remoteUnlockTrack.deviceId,error:x.message};renderRemoteUnlockStatus();message(x.message,true);}finally{remoteUnlockBusy=false;submit.disabled=false;}};
$('filterForm').onsubmit=e=>{e.preventDefault();renderLogs();};
$('includeInfo').onchange=renderLogs;
$('importUsers').onclick=async()=>{if(!confirm('Nhập người dùng cũ chưa tồn tại? Lịch mặc định cả ngày, 7 ngày/tuần.'))return;try{await task(()=>api('/api/import-users',{}));}catch(x){message(x.message,true);}};
$('refresh').onclick=()=>load().catch(e=>message(e.message,true));
for(const b of document.querySelectorAll('[data-view]'))b.onclick=()=>setView(b.dataset.view);
$('loginForm').onsubmit=async e=>{e.preventDefault();const f=e.currentTarget,b=dataOf(f);try{await setPersistence(auth,browserSessionPersistence);await signInWithEmailAndPassword(auth,b.email,b.password);f.elements.password.value='';}catch{message('Đăng nhập thất bại. Kiểm tra email/mật khẩu và kết nối.',true);}};
$('logout').onclick=async()=>{if(busy){message('Chờ thao tác lưu hoàn tất.',true);return;}await signOut(auth);};
onAuthStateChanged(auth,user=>{
 const g=++generation;admin=false;allowed=false;remoteUnlockTrack=null;remoteUnlockBusy=false;pollInterval=0;if(accountStop){accountStop();accountStop=null;}if(poll){clearInterval(poll);poll=null;}
 $('workspace').hidden=true;$('logout').hidden=true;$('login').hidden=!!user;$('identity').textContent=user?'Đang xác minh quyền truy cập…':'Chưa đăng nhập';model=null;currentView='overview';validityEditing=null;selectedCredentialUser=null;selectedLogTab='access';settingsDirty=false;resetUser();resetAccount();
 for(const id of ['userList','credentialList','deviceList','commandList','accessLog','auditLog','systemLog','logSummary','accountList','alertList','summaryCards','readinessList','fingerprintJobs','remoteUnlockStatus'])$(id).replaceChildren();$('remoteUnlockStatus').hidden=true;
 if(!user)return;
 accountStop=onValue(ref(db,`accounts/${user.uid}`),async snapshot=>{
  if(g!==generation)return;const revision=++accessRevision;const a=snapshot.val();$('workspace').hidden=true;
  if(!['Administrator','User'].includes(a?.role)||a.enabled!==true){allowed=false;admin=false;$('workspace').hidden=true;message('Tài khoản chưa được cấp quyền hoặc đã bị vô hiệu hóa.',true);await signOut(auth).catch(()=>{});return;}
  allowed=true;admin=a.role==='Administrator';$('identity').textContent=`${a.displayName||friendly(a.role)} · ${user.email} · ${friendly(a.role)}`;$('logout').hidden=false;
  try{await load();if(g!==generation||revision!==accessRevision||!allowed)return;$('workspace').hidden=false;message('Đã kết nối dashboard và backend.');if(!poll)schedulePoll(5000);}
  catch(e){if(g===generation)message(e.message,true);}
 },error=>{if(g!==generation)return;allowed=false;admin=false;$('workspace').hidden=true;message(`Không đọc được vai trò: ${error.code}`,true);});
});
resetUser();setDates($('credentialForm'));setDates($('fpForm'));resetAccount();syncCredentialType();

function setView(view){
 const adminViews=['devices','alerts','accounts','settings'];if(!admin&&adminViews.includes(view))view='overview';currentView=view;
 document.querySelectorAll('.view').forEach(el=>el.hidden=el.id!==view);
 document.querySelectorAll('[data-view]').forEach(el=>{const selected=el.dataset.view===view;el.classList.toggle('active',selected);el.setAttribute('aria-pressed',String(selected));});
}
function renderOverview(){
 $('scopeNote').textContent=admin?'Dashboard và Firebase đang hoạt động. Chưa đồng bộ ESP32; trạng thái cấu hình sẵn sàng không chứng minh khóa đã mở hoặc cảm biến đã hoạt động.':'Bạn chỉ xem dữ liệu được liên kết với tài khoản của mình. Các thao tác quản trị do Administrator thực hiện.';
 $('lastLoaded').textContent=`Dữ liệu tải lần cuối: ${date(lastLoaded)} · Tự cập nhật mỗi 5 giây khi có kết nối.`;
 const users=Object.values(model.users||{}),credentials=Object.values(model.credentials||{}),alarms=allEvents().filter(isAlarm),acks=Object.values(model.alertAcknowledgements||{});
 const unacknowledged=alarms.filter(e=>!acks.some(a=>a.deviceId===e.deviceId&&a.eventId===e.eventId));
 $('summaryCards').replaceChildren();const cards=[['Người dùng',users.length],['Được bật truy cập',users.filter(u=>u.enabled).length],['Xác thực đã kích hoạt',credentials.filter(c=>c.state==='ACTIVE').length]];
 if(admin)cards.push(['Thiết bị trực tuyến',Object.values(model.deviceStatus||{}).filter(d=>Date.now()-d.lastSeen<15000).length],['Cảnh báo chưa xác nhận',unacknowledged.length,'danger']);
 for(const [label,count,tone]of cards){const card=document.createElement('div');card.className=`summary-card ${tone||''}`;const n=document.createElement('strong');n.textContent=count;card.append(n,document.createTextNode(label));$('summaryCards').append(card);}
 $('readinessList').replaceChildren();if(!users.length)line($('readinessList'),admin?'Chưa có người dùng mở cửa. Tạo tại mục Người dùng.':'Tài khoản chưa được liên kết với người dùng mở cửa hoặc hồ sơ đã bị xóa. Liên hệ Admin.');
 const texts={DISABLED:'Đã vô hiệu hóa',NOT_YET_VALID:'Chưa đến thời hạn hiệu lực',EXPIRED:'Đã hết thời hạn hiệu lực',MISSING_CREDENTIAL:'Thiếu thông tin xác thực đang có hiệu lực',OUTSIDE_SCHEDULE:'Hiện ngoài lịch truy cập',CONFIG_READY:'Cấu hình đủ điều kiện tại thời điểm này'};
 for(const u of users){const check=readiness(u,model.credentials,model.serverTime||Date.now()),card=entry($('readinessList'),`${u.id} — ${u.name}`);const p=document.createElement('p');p.append(badge(texts[check.code],check.code==='CONFIG_READY'?'success':check.code==='DISABLED'||check.code==='EXPIRED'?'danger':'warning'));card.append(p);if(check.missing.length)line(card,`Cần bổ sung: ${check.missing.map(t=>t==='ANY'?'ít nhất một credential đã kích hoạt':friendly(t)).join(', ')}`);line(card,`Lịch truy cập: ${scheduleText(u.schedule)}`);if(u.policy==='TWO_FACTOR')line(card,'Hai yếu tố phải thuộc cùng người dùng và cùng phiên xác thực.');}
}
function allEvents(){return Object.values(model?.accessEvents||{}).flatMap(events=>Object.values(events)).sort((a,b)=>eventOrder(b,a));}
function renderAlerts(){
 $('alertList').replaceChildren();const acknowledged=Object.values(model.alertAcknowledgements||{});let count=0;
 for(const e of allEvents().filter(isAlarm)){
  const ack=acknowledged.find(a=>a.deviceId===e.deviceId&&a.eventId===e.eventId);if(ack&&!$('showAcknowledged').checked)continue;count++;
  const d=entry($('alertList'),`${friendly(e.reason)} · ${e.deviceId}`);d.classList.add('alert-entry');if(ack)d.classList.add('acknowledged');line(d,`${date(e.timestamp)} · Người dùng: ${e.userId||'Không xác định'} · Cửa: ${friendly(e.doorState)}`);
  if(ack)line(d,`Đã xác nhận xem lúc ${date(ack.acknowledgedAt)}`);else d.append(button('Xác nhận đã xem',()=>task(()=>api('/api/alert/acknowledge',{deviceId:e.deviceId,eventId:e.eventId})),'success'));
 }if(!count)line($('alertList'),'Chưa có cảnh báo phù hợp. Khi chưa kết nối phần cứng, đây không phải bằng chứng cửa đang an toàn.');
}
function renderFingerprintJobs(){
 $('fingerprintJobs').replaceChildren();const jobs=Object.values(model.commands||{}).filter(c=>['ENROLL_FINGERPRINT','DELETE_FINGERPRINT'].includes(c.type)).sort((a,b)=>b.createdAt-a.createdAt);
 if(!jobs.length)line($('fingerprintJobs'),'Chưa có yêu cầu vân tay.');
 for(const c of jobs){const d=entry($('fingerprintJobs'),`${friendly(c.type)} · ${c.userId||model.credentials[c.credentialId]?.userId||'—'} · ${c.deviceId}`),p=document.createElement('p');p.append(badge(friendly(commandState(c)),toneOf(commandState(c))));d.append(p);line(d,`Tạo: ${date(c.createdAt)} · Hết hạn nhận lệnh: ${date(c.expiresAt)}`);if(c.state==='CLAIMED')line(d,'Thiết bị đã nhận yêu cầu; đang chờ kết quả thực tế.');if(c.reason)line(d,`Kết quả: ${friendly(c.reason)}`);if(commandState(c)==='PENDING')d.append(button('Hủy yêu cầu',async()=>{if(confirm('Hủy yêu cầu chưa được thiết bị nhận?'))await task(()=>api('/api/command/cancel',{id:c.commandId}));},'danger'));}
}
function editValidity(c){validityEditing={id:c.id,state:c.state,updatedAt:c.updatedAt||c.createdAt||0};const f=$('validityForm');f.elements.id.value=c.id;f.elements.validFrom.value=local(c.validFrom);f.elements.validUntil.value=local(c.validUntil);f.hidden=false;f.scrollIntoView({behavior:'smooth'});}
$('validityForm').onsubmit=async e=>{e.preventDefault();if(!validityEditing)return;try{await task(()=>api('/api/credential/validity',{...dates(dataOf(e.currentTarget)),expectedState:validityEditing.state,expectedUpdatedAt:validityEditing.updatedAt}));validityEditing=null;$('validityForm').hidden=true;}catch(x){message(x.message,true);}};
$('cancelValidity').onclick=()=>{validityEditing=null;$('validityForm').hidden=true;};
function syncCredentialType(){const f=$('credentialForm'),u=selectedUser(f.elements.userId.value),allowedTypes=u?userFactors(u):factorTypes;for(const option of f.elements.type.options||[])option.disabled=!allowedTypes.includes(option.value);if(!allowedTypes.includes(f.elements.type.value))f.elements.type.value=allowedTypes.includes('RFID')?'RFID':allowedTypes[0]||'RFID';const currentPin=f.elements.type.value==='PIN';$('rfidField').hidden=currentPin;$('pinField').hidden=!currentPin;f.elements.uid.required=!currentPin;f.elements.uid.disabled=currentPin;f.elements.pin.required=currentPin;f.elements.pin.disabled=!currentPin;if(!currentPin)f.elements.pin.value='';}
$('credentialForm').elements.type.onchange=syncCredentialType;
function renderAccounts(){
 $('accountList').replaceChildren();for(const a of Object.values(model.accounts||{})){const d=entry($('accountList'),a.displayName||a.uid),p=document.createElement('p');p.className='status-row';p.append(badge(friendly(a.role),'info'),badge(a.enabled?'Được đăng nhập':'Đã vô hiệu hóa',a.enabled?'success':'danger'));d.append(p);line(d,`Email: ${a.email||'Tài khoản cũ chưa có email trong hồ sơ'}`);line(d,`UID: ${a.uid}`);line(d,`Liên kết mở cửa: ${a.accessUserId||'Không liên kết'}`);d.append(button('Sửa tài khoản',()=>editAccount(a),'secondary'));if(a.uid!==model.session.uid){d.append(button(a.enabled?'Vô hiệu hóa':'Cho phép đăng nhập',()=>task(()=>api('/api/account/save',{...a,enabled:!a.enabled,expectedUpdatedAt:a.updatedAt})),a.enabled?'danger':'success'));d.append(button('Xóa tài khoản',async()=>{const linked=a.accessUserId?` Hồ sơ mở cửa ${a.accessUserId} và credential của hồ sơ đó sẽ được giữ nguyên.`:'';if(!confirm(`Xóa tài khoản web ${a.displayName||a.email||a.uid} (${a.email||a.uid})? Quyền dashboard sẽ bị gỡ${linked}${a.role==='Administrator'?' Admin cuối cùng không thể bị xóa.':''}`))return;await task(()=>api('/api/account/delete',{uid:a.uid,expectedUpdatedAt:a.updatedAt}),r=>r.authDeleted?'Đã xóa tài khoản web và Firebase Authentication.':r.warning||'Đã xóa hồ sơ dashboard; tài khoản Authentication không còn tồn tại.');},'danger'));}}
}
function accountMode(){const f=$('accountForm'),create=!accountEditing&&f.elements.mode.value==='create';$('accountCreateFields').hidden=!create;$('accountUidField').hidden=create;f.elements.email.required=create;f.elements.password.required=create;f.elements.email.disabled=!create;f.elements.password.disabled=!create;f.elements.uid.required=!create;f.elements.uid.disabled=!!accountEditing;f.elements.mode.disabled=!!accountEditing;}
function resetAccount(){accountEditing=null;const f=$('accountForm');f.reset();$('accountTitle').textContent='Tạo tài khoản web';accountMode();}
function editAccount(a){accountEditing=a;const f=$('accountForm');f.reset();f.elements.mode.value='link';for(const k of ['uid','displayName','role'])f.elements[k].value=a[k];f.elements.accessUserId.value=a.accessUserId||'';f.elements.enabled.checked=a.enabled;$('accountTitle').textContent='Sửa tài khoản web';accountMode();f.scrollIntoView({behavior:'smooth'});}
$('accountForm').elements.mode.onchange=accountMode;$('cancelAccount').onclick=()=>{if(!busy)resetAccount();};
$('accountForm').onsubmit=async e=>{e.preventDefault();const f=e.currentTarget,b=dataOf(f);b.enabled=f.elements.enabled.checked;b.uid=accountEditing?.uid||b.uid;b.expectedUpdatedAt=accountEditing?accountEditing.updatedAt:null;try{await task(()=>api(!accountEditing&&b.mode==='create'?'/api/account/create':'/api/account/save',b));resetAccount();}catch(x){message(x.message,true);}finally{f.elements.password.value='';}};
function renderSettings(){if(settingsDirty)return;const settings=settingsOf(model);for(const name of ['authTimeoutSeconds','unlockSeconds','maxFailedAttempts','lockoutSeconds'])$('settingsForm').elements[name].value=settings[name];$('settingsForm').elements.doorHeldOpenSeconds.value=10;settingsBaseVersion=settings.version;$('settingsVersion').textContent=`Tdoor: 10 giây · Phiên bản thông số: ${settings.version||0}. Lưu để phát hành version mới nếu backend cũ đang lưu 30 giây.`;}
$('settingsForm').oninput=()=>{settingsDirty=true;$('settingsVersion').textContent='Có thay đổi chưa lưu. ESP32 và Wokwi chưa nhận thông số này.';};
$('resetSettings').onclick=()=>{settingsDirty=false;renderSettings();};
$('settingsForm').onsubmit=async e=>{e.preventDefault();const b=Object.fromEntries(Object.entries(dataOf(e.currentTarget)).map(([k,v])=>[k,Number(v)]));b.expectedVersion=settingsBaseVersion;try{await task(async()=>{await api('/api/settings/save',b);settingsDirty=false;});}catch(x){message(x.message,true);}};
$('showAcknowledged').onchange=renderAlerts;
function filteredEvents(){const f=dataOf($('filterForm')),from=f.from?vnEpoch(f.from):0,until=f.until?vnEpoch(f.until):Infinity;return allEvents().filter(e=>e.timestamp>=from&&e.timestamp<=until&&(!f.userId||e.userId===f.userId)&&(!f.deviceId||e.deviceId===f.deviceId)&&(!f.method||e.method===f.method)&&(!f.result||e.result===f.result));}
function downloadCsv(name,headers,rows){
 const cell=value=>{let text=String(value??'');if(/^[=+\-@\t\r]/.test(text))text="'"+text;return '"'+text.replaceAll('"','""')+'"';};
 const csv='\ufeff'+[headers,...rows].map(row=>row.map(cell).join(',')).join('\r\n');const url=URL.createObjectURL(new Blob([csv],{type:'text/csv;charset=utf-8'})),a=document.createElement('a');a.href=url;a.download=name;a.click();setTimeout(()=>URL.revokeObjectURL(url),1000);
}
$('exportAccess').onclick=()=>downloadCsv('SmartLock-NhatKyTruyCap.csv',['Thời gian Việt Nam','Mã sự kiện','Thiết bị','Người dùng','Phương thức','Kết quả','Lý do','Cửa','Mạng'],filteredEvents().map(e=>[date(e.timestamp),e.eventId,e.deviceId,e.userId,friendly(e.method),friendly(e.result),friendly(e.reason),friendly(e.doorState),friendly(e.networkState)]));
$('exportAudit').onclick=()=>{if(!admin)return;const f=dataOf($('filterForm')),from=f.from?vnEpoch(f.from):0,until=f.until?vnEpoch(f.until):Infinity;const rows=Object.values(model.audit||{}).filter(e=>e.timestamp>=from&&e.timestamp<=until&&(!f.userId||e.details?.userId===f.userId)&&(!f.deviceId||e.details?.deviceId===f.deviceId)).sort((a,b)=>b.timestamp-a.timestamp);downloadCsv('SmartLock-NhatKyQuanTri.csv',['Thời gian Việt Nam','UID người thực hiện','Thao tác','Chi tiết'],rows.map(e=>[date(e.timestamp),e.actor,friendly(e.type),auditDetails(e.details)]));};

function syncWholeDay(){const f=$('userForm');f.elements.startTime.disabled=f.elements.wholeDay.checked;f.elements.endTime.disabled=f.elements.wholeDay.checked||f.elements.untilMidnight.checked;f.elements.untilMidnight.disabled=f.elements.wholeDay.checked;}
$('userForm').elements.policy.onchange=syncPolicyFields;$('userForm').elements.wholeDay.onchange=syncWholeDay;$('userForm').elements.untilMidnight.onchange=syncWholeDay;syncPolicyFields();syncWholeDay();
