/*
 * 机器狗网页控制：
 *   1. 启动 SoftAP 热点 bk7258_web，默认地址 192.168.4.1；
 *   2. 内置 HTTP 服务：/ 返回控制页面，/api/cmd 执行终端命令，
 *      /api/fix 保存四路舵机偏差，/api/state 查询状态，/api/log 获取终端日志；
 *   3. 网页可控制动作、表情、set_angle、fix_1~fix_4 校准，并带语音文字输入和串口终端；
 *   4. 语音文字输入通过 /api/cmd?text= 接收文本，经 Web_ASR 拼音匹配后执行动作。
 */
#include "Web_control.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/time.h>
#include <components/system.h>
#include <components/log.h>
#include <components/netif.h>
#include <modules/wifi.h>
#include <modules/wifi_types.h>
#include <os/os.h>
#include "lwip/sockets.h"

#include "dog_ctrl.h"
#include "text_match.h"
#include "wifi_prov.h"
#include "audio_player.h"

#define TAG "web"
#define WEB_AP_SSID     "bk7258_web"
#define WEB_AP_IP       "192.168.4.1"
#define WEB_AP_MASK     "255.255.255.0"
#define WEB_HTTP_PORT   80
#define WEB_LOG_SIZE    3072

static char s_web_log[WEB_LOG_SIZE];   // 网页终端日志缓冲
static size_t s_web_log_len;

static char s_req[2048];               // HTTP 请求缓冲
static char s_hdr[256];                // HTTP 响应头缓冲
static char s_music_json[8192];        // 音乐列表/状态 JSON 缓冲
static char s_scan_json[3072];         // WiFi 扫描结果 JSON 缓冲

/* 控制页面：浅色简约风格，所有属性使用单引号，避免 C 字符串转义过多 */
static const char s_index_html[] =
"<!DOCTYPE html><html><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>BK7258 机器狗控制</title><style>"
"*{box-sizing:border-box}"
"body{font-family:-apple-system,'Segoe UI','PingFang SC','Microsoft YaHei',sans-serif;margin:0;padding:20px;color:#1a1a1a;background:#faf8f3;line-height:1.6;min-height:100vh;-webkit-text-size-adjust:100%}"
"h2{font-size:20px;margin:0 0 14px;font-weight:400;border-bottom:2px solid #1a1a1a;padding-bottom:8px}"
"h3{font-size:13px;margin:16px 0 6px;color:#666;font-weight:400;font-style:italic;letter-spacing:.3px}"
".card{background:transparent;border:none;border-top:1px solid #d0ccc0;border-radius:0;padding:14px 0;margin-bottom:0}"
".card:first-of-type{border-top:none}"
"button{padding:6px 12px;margin:2px;border:1px solid #1a1a1a;border-radius:0;background:transparent;color:#1a1a1a;font-size:13px;font-family:inherit;cursor:pointer;transition:background .12s,color .12s,border-color .12s;touch-action:manipulation}"
"button:hover{background:#1a1a1a;color:#faf8f3}"
"button:active{background:#666;border-color:#666}"
"button[data-a]:hover{background:#6a4a9a;border-color:#6a4a9a;color:#faf8f3}"
"button[data-a]:active{background:#5a3a8a;border-color:#5a3a8a}"
"button.face{color:#4a3a7a;border-color:#4a3a7a}"
"button.face:hover{background:#4a3a7a;color:#faf8f3}"
"button.stop{background:#fbe3e3;border-color:#e4a8a8;color:#b33a3a}"
"button.stop:hover{background:#b33a3a;border-color:#b33a3a;color:#faf8f3}"
"button.stop:active{background:#9a2e2e;border-color:#9a2e2e}"
"button.save{background:#dff3e4;border-color:#9fd4ae;color:#2e7d4f}"
"button.save:hover{background:#2e7d4f;border-color:#2e7d4f;color:#faf8f3}"
"button.save:active{background:#256840;border-color:#256840}"
"#btnAngle{background:#efe6fa;border-color:#c4a8e0;color:#5a3a8a}"
"#btnAngle:hover{background:#5a3a8a;border-color:#5a3a8a;color:#faf8f3}"
"#btnAngle:active{background:#48307a;border-color:#48307a}"
"#btnRefresh{background:#e6eaee;border-color:#b6c0ca;color:#4a5568}"
"#btnRefresh:hover{background:#4a5568;border-color:#4a5568;color:#faf8f3}"
"#btnRefresh:active{background:#384252;border-color:#384252}"
"#btnSend{background:#ddebfa;border-color:#9fc2e8;color:#2a5f9e}"
"#btnSend:hover{background:#2a5f9e;border-color:#2a5f9e;color:#faf8f3}"
"#btnSend:active{background:#1f4a80;border-color:#1f4a80}"
"input[type=number],input[type=text]{padding:6px 4px;margin:2px;border:none;border-bottom:1px solid #1a1a1a;border-radius:0;background:transparent;color:#1a1a1a;font-size:13px;font-family:inherit}"
"input[type=number]{width:56px;text-align:center}"
"input[type=text]{flex:1;min-width:170px}"
"input.num{width:56px;text-align:center;flex:none;min-width:0}"
"input:focus{outline:0;border-bottom:2px solid #1a1a1a}"
".row{display:flex;flex-wrap:wrap;align-items:center;gap:2px}"
"pre{background:#1a1a1a;color:#33dd33;padding:12px;border-radius:0;height:230px;overflow:auto;font-size:12px;line-height:1.6;white-space:pre-wrap;word-break:break-all;margin:8px 0 0;font-family:inherit}"
"pre::-webkit-scrollbar{width:8px}"
"pre::-webkit-scrollbar-thumb{background:#444}"
"#status{display:inline-block;padding:0;color:#1a1a1a;font-weight:400;font-style:italic;font-size:13px}"
".tip{font-size:12px;color:#666;margin-top:8px;line-height:1.7;font-style:italic}"
".hotspot{display:flex;flex-wrap:wrap;align-items:center;gap:10px;font-size:13px}"
".hotspot b{font-weight:600}"
".hotspot a{color:#5a3a8a}"
"#voiceInput{width:100%;padding:12px 10px;font-size:16px;border:2px solid #1a1a1a;border-radius:0;background:#fff;color:#1a1a1a;text-align:center;outline:none;margin:6px 0 0}"
"#voiceInput:focus{border-color:#6a4a9a;box-shadow:0 0 0 3px rgba(106,74,154,.15)}"
".mode-box{display:flex;align-items:center;gap:8px;font-size:13px;color:#333;margin-bottom:6px}"
".switch{position:relative;display:inline-block;width:42px;height:22px}"
".switch input{opacity:0;width:0;height:0}"
".slider{position:absolute;cursor:pointer;inset:0;background:#c9c9c9;border-radius:22px;transition:.2s}"
".slider:before{position:absolute;content:'';height:16px;width:16px;left:3px;bottom:3px;background:#fff;border-radius:50%;transition:.2s}"
".switch input:checked + .slider{background:#6a4a9a}"
".switch input:checked + .slider:before{transform:translateX(20px)}"
".voice-send{width:100%;padding:10px;margin-top:8px;border:2px solid #6a4a9a;border-radius:0;background:#6a4a9a;color:#fff;font-size:15px;font-weight:600;cursor:pointer;display:none}"
".voice-send:active{background:#5a3a8a;border-color:#5a3a8a}"
"#voiceStatus{text-align:center;font-size:13px;margin-top:10px;padding:6px;border-radius:0;background:#dff3e4;color:#2e7d4f}"
"#voiceStatus.err{background:#fbe3e3;color:#b33a3a}"
".music-list{max-height:180px;overflow:auto;border-top:1px solid #d0ccc0;border-bottom:1px solid #d0ccc0;margin:6px 0}"
".music-item{display:flex;align-items:center;gap:8px;padding:6px 4px;border-bottom:1px solid #eee;cursor:pointer;font-size:13px}"
".music-item:last-child{border-bottom:none}"
".music-item.active{color:#31c27c;font-weight:600}"
".music-item .mname{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}"
".music-item .mdur{color:#999;font-size:12px}"
".music-now{display:flex;justify-content:space-between;gap:8px;font-size:13px;margin-top:6px}"
"#musicTitle{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-weight:600}"
"#musicTime{color:#666;font-size:12px;flex:none}"
"#musicProgress,#musicVol{width:100%;accent-color:#31c27c}"
".music-ctrl{justify-content:center;gap:8px;margin-top:4px}"
"@media(max-width:480px){"
"body{padding:10px}"
"h2{font-size:18px}"
".card{padding:10px 0}"
"button{padding:8px 10px;font-size:13px}"
"input[type=number],input[type=text]{font-size:16px;padding:6px 4px}"
"input[type=number],input.num{width:52px}"
"input[type=text]{min-width:0}"
".row{gap:4px}"
"pre{height:200px}"
".hotspot{gap:6px;line-height:1.8}"
"}"
"</style></head><body>"
"<h2>BK7258 机器狗控制</h2>"
"<div class='card'><div class='hotspot'>热点：<b>bk7258_web</b>　地址：<b>192.168.4.1</b>　<span id='status'>状态加载中...</span>　<a href='/wifi'>WiFi配网</a></div></div>"
"<div class='card'><h3>动作</h3><div class='row'>"
"<button data-a='0'>0 放松趴下</button><button data-a='1'>1 坐下</button>"
"<button data-a='2'>2 站立</button><button data-a='3'>3 趴下</button>"
"<button data-a='4'>4 前进</button><button data-a='5'>5 后退</button>"
"<button data-a='6'>6 左转</button><button data-a='7'>7 右转</button>"
"<button data-a='8'>8 摇摆</button><button data-a='9'>9 招手</button><button class='stop' id='btnStop'>停止</button>"
"</div><h3>表情</h3><div class='row'>"
"<button class='face' data-f='0'>0 睡觉</button><button class='face' data-f='1'>1 瞪大眼</button>"
"<button class='face' data-f='2'>2 快乐</button><button class='face' data-f='3'>3 狂热</button>"
"<button class='face' data-f='4'>4 非常快乐</button><button class='face' data-f='5'>5 眼睛</button>"
"<button class='face' data-f='6'>6 时钟</button>"
"</div></div>"
"<div class='card'><h3>设置角度（set_angle）</h3><div class='row'>"
"<input id='a1' type='number' min='0' max='180' value='90'>"
"<input id='a2' type='number' min='0' max='180' value='90'>"
"<input id='a3' type='number' min='0' max='180' value='90'>"
"<input id='a4' type='number' min='0' max='180' value='90'>"
"<button id='btnAngle'>发送 set_angle</button></div>"
"<h3>舵机偏差校准 fix_1 ~ fix_4（掉电保存）</h3><div class='row'>"
"<input id='f1' type='text' class='num' inputmode='text' placeholder='-90~90' value='0'>"
"<input id='f2' type='text' class='num' inputmode='text' placeholder='-90~90' value='0'>"
"<input id='f3' type='text' class='num' inputmode='text' placeholder='-90~90' value='0'>"
"<input id='f4' type='text' class='num' inputmode='text' placeholder='-90~90' value='0'>"
"<button class='save' id='btnFix'>保存校准</button>"
"<button id='btnRefresh'>读取已保存值</button></div>"
"<div class='tip'>偏差会叠加到所有动作和 set_angle 输出角度，例如 set_angle 90 90 90 90 + fix -1 -2 0 3 实际输出 89 88 90 93。</div>"
"</div>"
"<div class='card'><h3>语音文字输入</h3>"
"<div class='mode-box'><span id='modeLabel'>自动发送</span>"
"<label class='switch'><input type='checkbox' id='autoSend' checked><span class='slider'></span></label></div>"
"<input id='voiceInput' type='text' placeholder='点这里，再用键盘上的语音键说话' autocomplete='off' autocorrect='off' autocapitalize='off' spellcheck='false'>"
"<button id='btnVoiceSend' class='voice-send'>发送指令</button>"
"<div class='tip' id='voiceTip'>点击输入框 → 手机键盘弹出 → 点键盘上的麦克风 → 说出指令（如“左转”“前进”）</div>"
"<div id='voiceStatus'>等待语音输入...</div>"
"</div>"
"<div class='card'><h3>音乐播放器</h3>"
"<div id='musicInfo'>正在扫描 SD 卡...</div>"
"<div id='musicList' class='music-list'></div>"
"<div class='music-now'><span id='musicTitle'>—</span><span id='musicTime'>0:00 / 0:00</span></div>"
"<input type='range' id='musicProgress' min='0' max='100' value='0'>"
"<div class='row music-ctrl'>"
"<button id='musicPrev'>上一首</button><button id='musicPlay'>播放</button>"
"<button id='musicNext'>下一首</button><button id='musicMode'>顺序</button>"
"<button id='musicStop'>停止</button><button id='musicRefresh'>刷新列表</button></div>"
"<div class='row'><span style='font-size:12px;color:#666'>音量</span>"
"<input type='range' id='musicVol' min='0' max='100' value='5' style='flex:1'>"
"<span id='musicVolVal' style='font-size:12px;width:38px;text-align:right'>5%</span></div>"
"</div>"
"<div class='card'><h3>串口终端</h3><div class='row'>"
"<input id='cmd' type='text' placeholder='例如 dog action 4 / set_angle 90 90 90 90 / fix -1 -2 0 3'>"
"<button id='btnSend'>发送</button></div><pre id='term'></pre></div>"
"<script>"
"async function api(p,b){const o=b===undefined?{}:{method:'POST',body:b};const r=await fetch(p,o);return await r.text();}"
"async function cmd(c){await api('/api/cmd',c);await refreshLog();await loadState();}"
"document.querySelectorAll('button[data-a]').forEach(function(b){b.onclick=function(){cmd('dog action '+b.dataset.a);};});"
"document.querySelectorAll('button[data-f]').forEach(function(b){b.onclick=function(){cmd('dog face '+b.dataset.f);};});"
"document.getElementById('btnStop').onclick=function(){cmd('dog stop');};"
"document.getElementById('btnAngle').onclick=function(){var a=[1,2,3,4].map(function(i){return document.getElementById('a'+i).value.trim();});cmd('set_angle '+a.join(' '));};"
"document.getElementById('btnFix').onclick=function(){var f=[1,2,3,4].map(function(i){return document.getElementById('f'+i).value.trim();});cmd('fix '+f.join(' '));};"
"document.getElementById('btnRefresh').onclick=function(){loadState(true);};"
"document.getElementById('btnSend').onclick=sendCmd;"
"function sendCmd(){var e=document.getElementById('cmd');if(!e.value.trim())return;cmd(e.value.trim());e.value='';}"
"document.getElementById('cmd').addEventListener('keydown',function(e){if(e.key==='Enter')sendCmd();});"
"const voiceInput=document.getElementById('voiceInput');"
"const voiceStatus=document.getElementById('voiceStatus');"
"const autoSend=document.getElementById('autoSend');"
"const btnVoiceSend=document.getElementById('btnVoiceSend');"
"const modeLabel=document.getElementById('modeLabel');"
"const voiceTip=document.getElementById('voiceTip');"
"const VOICE_DEBOUNCE_MS=800;"
"let voiceTimer=null,lastVoice='';"
"function updateVoiceMode(){const a=autoSend.checked;clearTimeout(voiceTimer);btnVoiceSend.style.display=a?'none':'block';modeLabel.textContent=a?'自动发送':'手动发送';voiceTip.textContent=a?'点击输入框 → 键盘麦克风说话 → 说完自动发送':'点击输入框 → 键盘麦克风说话 → 说完点下方“发送指令”';}"
"autoSend.addEventListener('change',updateVoiceMode);updateVoiceMode();"
"voiceInput.addEventListener('input',function(){clearTimeout(voiceTimer);if(!autoSend.checked)return;const t=voiceInput.value.trim();if(!t)return;voiceTimer=setTimeout(function(){if(t===lastVoice)return;sendVoice(t);},VOICE_DEBOUNCE_MS);});"
"voiceInput.addEventListener('keydown',function(e){if(e.key!=='Enter')return;e.preventDefault();clearTimeout(voiceTimer);const t=voiceInput.value.trim();if(!t)return;if(autoSend.checked&&t===lastVoice)return;sendVoice(t);});"
"btnVoiceSend.addEventListener('click',function(){const t=voiceInput.value.trim();if(t)sendVoice(t);});"
"async function sendVoice(text){lastVoice=text;voiceStatus.textContent='发送中：'+text;voiceStatus.classList.remove('err');try{const r=await fetch('/api/cmd?text='+encodeURIComponent(text),{cache:'no-store'});const msg=await r.text();if(!r.ok)throw new Error(msg||('HTTP '+r.status));voiceStatus.textContent='已发送：'+text+' → '+msg;voiceInput.value='';lastVoice='';refreshLog();loadState(false);}catch(e){lastVoice='';voiceStatus.textContent='发送失败：'+e.message;voiceStatus.classList.add('err');}}"
"async function loadState(syncFix){try{var s=JSON.parse(await api('/api/state'));"
"var an=s.action<=9?['放松趴下','坐下','站立','趴下','前进','后退','左转','右转','摇摆','招手'][s.action]:'空闲';"
"var fn=['睡觉','瞪大眼','快乐','狂热','非常快乐','眼睛','时钟'][s.face]||'未知';"
"document.getElementById('status').textContent='动作:'+an+' 表情:'+fn+' 偏差:'+s.fix.join(',')+' 网络:'+(s.ip||'未连接');"
"if(syncFix)for(var i=0;i<4;i++)document.getElementById('f'+(i+1)).value=s.fix[i];}catch(e){}}"
"async function refreshLog(){try{var t=await api('/api/log');var e=document.getElementById('term');e.textContent=t;e.scrollTop=e.scrollHeight;}catch(e){}}"
"const musicList=document.getElementById('musicList'),musicInfo=document.getElementById('musicInfo'),musicTitle=document.getElementById('musicTitle'),musicTime=document.getElementById('musicTime'),musicProgress=document.getElementById('musicProgress'),musicVol=document.getElementById('musicVol'),musicVolVal=document.getElementById('musicVolVal'),musicPlay=document.getElementById('musicPlay');"
"let musicTracks=[],musicPlaying=false,musicCurrent='',musicDur=0,musicDragging=false,musicMode='order';"
"const musicModes=['order','single','shuffle'];"
"function musicFmt(s){if(!isFinite(s)||s<0)s=0;var m=Math.floor(s/60),r=Math.floor(s%60);return m+':'+(r<10?'0':'')+r;}"
"function musicHighlight(file){document.querySelectorAll('.music-item').forEach(function(e){e.classList.toggle('active',e.dataset.file===file);});}"
"async function loadMusicList(){musicInfo.textContent='正在扫描 SD 卡...';try{var d=JSON.parse(await api('/api/music/list'));musicTracks=d.files||[];}catch(e){musicTracks=[];}musicList.innerHTML='';if(!musicTracks.length){musicInfo.textContent='SD 卡中未找到 MP3 文件';return;}musicInfo.textContent='共 '+musicTracks.length+' 首';musicTracks.forEach(function(t,i){var row=document.createElement('div');row.className='music-item';row.dataset.file=t.name;var n=document.createElement('span');n.className='mname';n.textContent=(i+1)+'. '+t.name;var u=document.createElement('span');u.className='mdur';u.textContent=t.dur?musicFmt(t.dur):'';row.appendChild(n);row.appendChild(u);row.onclick=function(){playMusic(t.name);};musicList.appendChild(row);});musicHighlight(musicCurrent);}"
"async function playMusic(file){musicCurrent=file;musicHighlight(file);await api('/api/music/play','file='+encodeURIComponent(file));loadMusicState();}"
"async function toggleMusic(){if(!musicCurrent){if(musicTracks.length)playMusic(musicTracks[0].name);return;}await api(musicPlaying?'/api/music/pause':'/api/music/resume','');loadMusicState();}"
"function musicStep(d){if(!musicTracks.length)return;var i=musicTracks.findIndex(function(t){return t.name===musicCurrent;});var n=musicMode==='shuffle'?Math.floor(Math.random()*musicTracks.length):(i+d+musicTracks.length)%musicTracks.length;playMusic(musicTracks[n].name);}"
"async function loadMusicState(){try{var s=JSON.parse(await api('/api/music/state'));musicPlaying=!!s.playing;musicPlay.textContent=musicPlaying?'暂停':'播放';if(s.file&&s.file!==musicCurrent){musicCurrent=s.file;musicHighlight(musicCurrent);}musicTitle.textContent=s.file||'—';musicDur=s.dur||0;musicTime.textContent=musicFmt(s.pos||0)+' / '+musicFmt(musicDur);if(!musicDragging&&musicDur>0)musicProgress.value=Math.round((s.pos/musicDur)*100);if(typeof s.vol==='number'&&document.activeElement!==musicVol){musicVol.value=s.vol;musicVolVal.textContent=s.vol+'%';}if(s.mode&&musicModes.indexOf(s.mode)>=0&&s.mode!==musicMode){musicMode=s.mode;document.getElementById('musicMode').textContent={order:'顺序',single:'单曲',shuffle:'随机'}[musicMode];}}catch(e){}}"
"musicPlay.onclick=toggleMusic;document.getElementById('musicPrev').onclick=function(){musicStep(-1);};document.getElementById('musicNext').onclick=function(){musicStep(1);};document.getElementById('musicStop').onclick=async function(){await api('/api/music/stop','');musicCurrent='';musicHighlight('');loadMusicState();};document.getElementById('musicRefresh').onclick=loadMusicList;document.getElementById('musicMode').onclick=async function(){var i=musicModes.indexOf(musicMode);musicMode=musicModes[(i+1)%musicModes.length];document.getElementById('musicMode').textContent={order:'顺序',single:'单曲',shuffle:'随机'}[musicMode];await api('/api/music/mode','mode='+musicMode);};musicProgress.addEventListener('input',function(){musicDragging=true;});musicProgress.addEventListener('change',async function(){musicDragging=false;await api('/api/music/seek','ratio='+(musicProgress.value/100));loadMusicState();});musicVol.addEventListener('input',function(){musicVolVal.textContent=musicVol.value+'%';});musicVol.addEventListener('change',async function(){await api('/api/music/vol','level='+musicVol.value);});loadMusicList();loadMusicState();setInterval(loadMusicState,800);"
"loadState(true);refreshLog();setInterval(refreshLog,800);setInterval(function(){loadState(false);},1500);"
"</script></body></html>";

/* WiFi 配网页面：上电热点未连接路由器时返回此页 */
static const char s_wifi_html[] =
"<!DOCTYPE html><html><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>BK7258 WiFi 配网</title><style>"
"*{box-sizing:border-box}"
"body{font-family:-apple-system,'Segoe UI','PingFang SC','Microsoft YaHei',sans-serif;margin:0;padding:20px;background:#faf8f3;color:#1a1a1a;min-height:100vh}"
"h2{font-size:20px;margin:0 0 14px;font-weight:400;border-bottom:2px solid #1a1a1a;padding-bottom:8px}"
".card{border-top:1px solid #d0ccc0;padding:12px 0}"
".tip{font-size:12px;color:#666;line-height:1.8;margin-bottom:10px}"
".row{display:flex;flex-wrap:wrap;align-items:center;gap:6px;margin:6px 0}"
"button{padding:8px 12px;border:1px solid #1a1a1a;background:transparent;color:#1a1a1a;font-size:14px;cursor:pointer}"
"button:active{background:#666;color:#fff}"
"button.primary{background:#6a4a9a;border-color:#6a4a9a;color:#fff}"
"input{flex:1;min-width:160px;padding:10px 8px;border:1px solid #1a1a1a;background:#fff;font-size:16px}"
"#list{margin:8px 0;max-height:220px;overflow:auto}"
".ap{display:block;width:100%;text-align:left;border:none;border-bottom:1px solid #ddd;padding:8px 4px;font-size:14px}"
"#status{margin-top:10px;padding:8px;background:#dff3e4;color:#2e7d4f;font-size:14px;text-align:center}"
"#status.err{background:#fbe3e3;color:#b33a3a}"
"a{color:#5a3a8a;font-size:13px}"
"</style></head><body>"
"<h2>BK7258 WiFi 配网</h2>"
"<div class='card'>"
"<div class='row'>热点：<b>bk7258_web</b>　地址：<b>192.168.4.1</b></div>"
"<div class='tip'>手机连接热点 bk7258_web 后打开本页：先扫描并选择路由器 WiFi，输入密码连接；连接成功后设备自动关闭热点并接入该路由器，手机请连接同一路由器后访问设备 IP。</div>"
"<div class='row'><button id='btnScan'>扫描附近 WiFi</button><span id='scanStatus'></span></div>"
"<div id='list'></div>"
"<div class='row'><input id='ssid' type='text' placeholder='WiFi 名称（SSID）' autocomplete='off'></div>"
"<div class='row'><input id='pass' type='password' placeholder='WiFi 密码（开放网络可留空）' autocomplete='off'></div>"
"<div class='row'><button class='primary' id='btnConnect'>连接 WiFi</button></div>"
"<div id='status'>未连接</div>"
"</div>"
"<script>"
"const list=document.getElementById('list'),statusEl=document.getElementById('status'),ssidEl=document.getElementById('ssid'),passEl=document.getElementById('pass'),scanStatus=document.getElementById('scanStatus');"
"let pollTimer=null;"
"function setStatus(t,err){statusEl.textContent=t;statusEl.className=err?'err':'';}"
"async function scan(){scanStatus.textContent='扫描中...';list.innerHTML='';try{const r=await fetch('/api/wifi/scan',{cache:'no-store'});if(!r.ok)throw new Error(await r.text());const aps=await r.json();scanStatus.textContent=aps.length?('找到 '+aps.length+' 个 WiFi'):'没有扫描到 WiFi';aps.forEach(function(ap){const b=document.createElement('button');b.className='ap';b.textContent=ap.ssid+'  ('+ap.rssi+'dBm'+(ap.sec?' 加密':' 开放')+')';b.onclick=function(){ssidEl.value=ap.ssid;passEl.focus();};list.appendChild(b);});}catch(e){scanStatus.textContent='扫描失败';setStatus('扫描失败：'+e.message,true);}}"
"async function check(){try{const r=await fetch('/api/wifi/status',{cache:'no-store'});const s=await r.json();if(s.connected){setStatus('连接成功，设备 IP：'+s.ip+'；热点即将关闭，请连接同一路由器后访问 http://'+s.ip+'/');return true;}setStatus('未连接，请选择 WiFi 并输入密码');}catch(e){setStatus('查询状态失败：'+e.message,true);}return false;}"
"async function connect(){const ssid=ssidEl.value.trim();if(!ssid){setStatus('请先选择或输入 WiFi 名称',true);return;}setStatus('正在连接 '+ssid+' ...');try{const r=await fetch('/api/wifi',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'ssid='+encodeURIComponent(ssid)+'&pass='+encodeURIComponent(passEl.value)});const t=await r.text();if(!r.ok||t.indexOf('OK')!==0)throw new Error(t||('HTTP '+r.status));setStatus('已提交，等待获取 IP...');if(!pollTimer)pollTimer=setInterval(function(){check().then(function(ok){if(ok)clearInterval(pollTimer);});},1000);}catch(e){setStatus('连接失败：'+e.message,true);}}"
"document.getElementById('btnScan').onclick=scan;document.getElementById('btnConnect').onclick=connect;"
"check();scan();"
"</script></body></html>";

static void web_send_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        int n = send(fd, buf, len, 0);

        if (n <= 0)
            break;
        buf += n;
        len -= (size_t)n;
    }
}

static void web_send(int fd, int code, const char *type, const char *body, size_t len)
{
    int n = snprintf(s_hdr, sizeof(s_hdr),
                     "HTTP/1.1 %d OK\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %u\r\n"
                     "Cache-Control: no-store\r\n"
                     "Connection: close\r\n\r\n",
                     code, type, (unsigned int)len);

    if (n > 0)
        web_send_all(fd, s_hdr, (size_t)n);
    if (body && len > 0)
        web_send_all(fd, body, len);
}

static void web_send_text(int fd, int code, const char *text)
{
    web_send(fd, code, "text/plain; charset=utf-8", text, strlen(text));
}

static void web_log_append(const char *text)
{
    size_t n = strlen(text);

    if (s_web_log_len + n >= sizeof(s_web_log))
        s_web_log_len = 0;   // 日志满了直接清空，避免复杂环形逻辑
    if (n >= sizeof(s_web_log) - 1) {
        text += n - (sizeof(s_web_log) - 1);
        n = sizeof(s_web_log) - 1;
    }
    memcpy(s_web_log + s_web_log_len, text, n);
    s_web_log_len += n;
    s_web_log[s_web_log_len] = '\0';
}

/* 去掉字符串末尾的 \r \n 和空格 */
static void trim_tail(char *s)
{
    size_t n = strlen(s);

    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}

/* 十六进制字符转数值，成功返回 1，失败返回 0 */
static int hex_val(char c, uint8_t *val)
{
    if (c >= '0' && c <= '9') {
        *val = (uint8_t)(c - '0');
        return 1;
    }
    if (c >= 'a' && c <= 'f') {
        *val = (uint8_t)(c - 'a' + 10);
        return 1;
    }
    if (c >= 'A' && c <= 'F') {
        *val = (uint8_t)(c - 'A' + 10);
        return 1;
    }
    return 0;
}

/* 解码 URL 查询参数：%XX 转原始字节，+ 转空格 */
static void url_decode(char *dst, size_t dst_size, const char *src)
{
    size_t i = 0;

    while (*src && i + 1 < dst_size) {
        if (*src == '%' && src[1] && src[2]) {
            uint8_t hi, lo;

            if (hex_val(src[1], &hi) && hex_val(src[2], &lo)) {
                dst[i++] = (char)((hi << 4) | lo);
                src += 3;
                continue;
            }
        }
        dst[i++] = (*src == '+') ? ' ' : *src;
        src++;
    }
    dst[i] = '\0';
}

/* 从 application/x-www-form-urlencoded 请求体中取字段并 URL 解码 */
static int form_get(const char *body, const char *key, char *out, size_t out_size)
{
    size_t klen = strlen(key);
    const char *p = body;

    if (!body || !key || !out || out_size == 0)
        return 0;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *val = p + klen + 1;
            const char *end = strchr(val, '&');
            size_t len = end ? (size_t)(end - val) : strlen(val);
            char tmp[256];

            if (len >= sizeof(tmp))
                len = sizeof(tmp) - 1;
            memcpy(tmp, val, len);
            tmp[len] = '\0';
            url_decode(out, out_size, tmp);
            return 1;
        }
        p = strchr(p, '&');
        if (!p)
            break;
        p++;
    }
    return 0;
}

static void web_handle_client(int fd)
{
    struct timeval tv = {2, 0};
    int total;
    int header_end;
    int content_len = 0;
    char method[8] = {0};
    char path[512] = {0};
    char *cl;
    char *body;
    size_t body_len;

    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    total = recv(fd, s_req, sizeof(s_req) - 1, 0);
    if (total <= 0)
        return;
    s_req[total] = '\0';

    // 找到请求头结束位置，并解析 Content-Length 读取完整 POST body
    char *end = strstr(s_req, "\r\n\r\n");
    if (!end) {
        web_send(fd, 400, "text/plain", "bad request", 11);
        return;
    }
    header_end = (int)(end - s_req) + 4;
    cl = strstr(s_req, "Content-Length:");
    if (cl)
        content_len = atoi(cl + 15);
    if (content_len < 0)
        content_len = 0;
    if (content_len > (int)sizeof(s_req) - 1)
        content_len = (int)sizeof(s_req) - 1;

    while (total - header_end < content_len && total < (int)sizeof(s_req) - 1) {
        int n = recv(fd, s_req + total, (size_t)(sizeof(s_req) - 1 - total), 0);

        if (n <= 0)
            break;
        total += n;
        s_req[total] = '\0';
    }

    // 请求行解析在修改字符串前完成
    sscanf(s_req, "%7s %511s", method, path);
    *end = '\0';
    body = s_req + header_end;
    body_len = (total > header_end) ? (size_t)(total - header_end) : 0;
    body[body_len] = '\0';

    if (strcmp(method, "GET") == 0 && (strcmp(path, "/") == 0 ||
                                       strcmp(path, "/index.html") == 0)) {
        // 未连接路由器时先显示配网页，连接成功后显示机器狗控制页
        if (wifi_prov_is_connected(NULL, 0))
            web_send(fd, 200, "text/html; charset=utf-8", s_index_html, strlen(s_index_html));
        else
            web_send(fd, 200, "text/html; charset=utf-8", s_wifi_html, strlen(s_wifi_html));
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/control") == 0) {
        // 未配网成功不允许进入控制界面
        if (wifi_prov_is_connected(NULL, 0))
            web_send(fd, 200, "text/html; charset=utf-8", s_index_html, strlen(s_index_html));
        else
            web_send(fd, 200, "text/html; charset=utf-8", s_wifi_html, strlen(s_wifi_html));
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/wifi") == 0) {
        web_send(fd, 200, "text/html; charset=utf-8", s_wifi_html, strlen(s_wifi_html));
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/wifi/scan") == 0) {
        if (wifi_prov_scan_json(s_scan_json, sizeof(s_scan_json)))
            web_send(fd, 200, "application/json", s_scan_json, strlen(s_scan_json));
        else
            web_send_text(fd, 500, "ERR: scan failed");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/wifi/status") == 0) {
        char ip[32] = {0};
        char json[128];
        int connected = wifi_prov_is_connected(ip, sizeof(ip));

        snprintf(json, sizeof(json), "{\"connected\":%s,\"ip\":\"%s\"}",
                 connected ? "true" : "false", ip);
        web_send(fd, 200, "application/json", json, strlen(json));
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/log") == 0) {
        if (!wifi_prov_is_connected(NULL, 0))
            web_send_text(fd, 403, "ERR: 请先完成 WiFi 配网");
        else
            web_send(fd, 200, "text/plain; charset=utf-8", s_web_log, s_web_log_len);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/state") == 0) {
        uint16_t action, face;
        int16_t fix[4];
        char ip[32] = {0};
        char json[256];

        if (!wifi_prov_is_connected(ip, sizeof(ip))) {
            web_send_text(fd, 403, "ERR: 请先完成 WiFi 配网");
            return;
        }
        dog_ctrl_get_state(&action, &face, fix);
        snprintf(json, sizeof(json),
                 "{\"action\":%u,\"face\":%u,\"fix\":[%d,%d,%d,%d],\"ip\":\"%s\"}",
                 (unsigned int)action, (unsigned int)face,
                 fix[0], fix[1], fix[2], fix[3], ip);
        web_send(fd, 200, "application/json", json, strlen(json));
    } else if (strcmp(method, "GET") == 0 && strncmp(path, "/api/cmd", 8) == 0) {
        if (!wifi_prov_is_connected(NULL, 0)) {
            web_send_text(fd, 403, "ERR: 请先完成 WiFi 配网");
            return;
        }
        char text[256];
        char result[256];
        char resp[512];
        char *query = strchr(path, '?');
        char *amp;
        uint8_t action = TEXT_MATCH_NONE;
        uint16_t audio_id = 0;
        const char *keyword = NULL;

        if (!query || strncmp(query + 1, "text=", 5) != 0) {
            web_send(fd, 400, "text/plain", "missing text", 12);
            return;
        }
        // 页面只传 text 一个参数，遇到 & 截断，避免把后续参数拼进文本
        amp = strchr(query + 1, '&');
        if (amp)
            *amp = '\0';
        url_decode(text, sizeof(text), query + 6);
        trim_tail(text);
        if (text[0] == '\0') {
            web_send(fd, 400, "text/plain", "empty text", 10);
            return;
        }

        if (text_match_find(text, &action, &audio_id, &keyword)) {
            if (action == TEXT_MATCH_STOP)
                dog_ctrl_stop(result, sizeof(result));
            else if (action != TEXT_MATCH_NONE)
                dog_ctrl_set_action(action, result, sizeof(result));
            else
                snprintf(result, sizeof(result), "OK 无动作");
            if (audio_id && audio_player_play(audio_id))
                snprintf(resp, sizeof(resp), "%s -> %s (语音 %u)", keyword, result, (unsigned int)audio_id);
            else
                snprintf(resp, sizeof(resp), "%s -> %s", keyword, result);
        } else {
            snprintf(resp, sizeof(resp), "未匹配动作: %s", text);
        }
        web_log_append("> 语音: ");
        web_log_append(text);
        web_log_append("\n");
        web_log_append(resp);
        web_log_append("\n");
        BK_LOGI(TAG, "voice text: %s => %s\r\n", text, resp);
        web_send(fd, 200, "text/plain; charset=utf-8", resp, strlen(resp));
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/wifi") == 0) {
        char ssid[33];
        char pass[65];
        char resp[128];

        trim_tail(body);
        if (!form_get(body, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
            web_send_text(fd, 200, "ERR: 缺少 WiFi 名称");
            return;
        }
        if (!form_get(body, "pass", pass, sizeof(pass)))
            pass[0] = '\0';
        if (wifi_prov_connect(ssid, pass)) {
            web_log_append("> WiFi: ");
            web_log_append(ssid);
            web_log_append("\n");
            BK_LOGI(TAG, "wifi connect request: %s\r\n", ssid);
            snprintf(resp, sizeof(resp), "OK: 正在连接 %s", ssid);
            web_send_text(fd, 200, resp);
        } else {
            web_send_text(fd, 200, "ERR: WiFi 参数错误或启动失败");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/cmd") == 0) {
        if (!wifi_prov_is_connected(NULL, 0)) {
            web_send_text(fd, 403, "ERR: 请先完成 WiFi 配网");
            return;
        }
        trim_tail(body);
        if (body[0] == '\0') {
            web_send(fd, 200, "text/plain", "ERR: empty command", 17);
        } else {
            char out[512];

            web_log_append("> ");
            web_log_append(body);
            web_log_append("\n");
            dog_ctrl_exec(body, out, sizeof(out));
            web_log_append(out);
            web_log_append("\n");
            web_send(fd, 200, "text/plain; charset=utf-8", out, strlen(out));
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/fix") == 0) {
        char cmd[128];
        char out[512];

        if (!wifi_prov_is_connected(NULL, 0)) {
            web_send_text(fd, 403, "ERR: 请先完成 WiFi 配网");
            return;
        }
        trim_tail(body);
        snprintf(cmd, sizeof(cmd), "fix %s", body);
        web_log_append("> ");
        web_log_append(cmd);
        web_log_append("\n");
        dog_ctrl_exec(cmd, out, sizeof(out));
        web_log_append(out);
        web_log_append("\n");
        web_send(fd, 200, "text/plain; charset=utf-8", out, strlen(out));
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/music/list") == 0) {
        int n = audio_player_list_json(s_music_json, sizeof(s_music_json));
        if (n >= 0)
            web_send(fd, 200, "application/json; charset=utf-8", s_music_json, (size_t)n);
        else
            web_send_text(fd, 500, "ERR: list failed");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/music/state") == 0) {
        int n = audio_player_state_json(s_music_json, sizeof(s_music_json));
        if (n >= 0)
            web_send(fd, 200, "application/json; charset=utf-8", s_music_json, (size_t)n);
        else
            web_send_text(fd, 500, "ERR: state failed");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/play") == 0) {
        char file[256];

        trim_tail(body);
        if (!form_get(body, "file", file, sizeof(file)) || file[0] == '\0')
            web_send_text(fd, 400, "ERR: missing file");
        else if (audio_player_play_file(file))
            web_send_text(fd, 200, "OK");
        else
            web_send_text(fd, 404, "ERR: file not found");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/pause") == 0) {
        audio_player_pause();
        web_send_text(fd, 200, "OK");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/resume") == 0) {
        audio_player_resume();
        web_send_text(fd, 200, "OK");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/stop") == 0) {
        audio_player_stop();
        web_send_text(fd, 200, "OK");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/seek") == 0) {
        char val[32];

        trim_tail(body);
        if (!form_get(body, "ratio", val, sizeof(val)))
            web_send_text(fd, 400, "ERR: missing ratio");
        else {
            float ratio = strtof(val, NULL);

            if (ratio < 0)
                ratio = 0;
            if (ratio > 1)
                ratio = 1;
            audio_player_seek((uint32_t)(ratio * 100.0f + 0.5f));
            web_send_text(fd, 200, "OK");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/vol") == 0) {
        char val[32];

        trim_tail(body);
        if (!form_get(body, "level", val, sizeof(val)))
            web_send_text(fd, 400, "ERR: missing level");
        else {
            int level = atoi(val);

            if (level < 0)
                level = 0;
            if (level > 100)
                level = 100;
            audio_player_set_volume((uint8_t)level);
            web_send_text(fd, 200, "OK");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/mode") == 0) {
        char val[32];

        trim_tail(body);
        if (!form_get(body, "mode", val, sizeof(val)))
            web_send_text(fd, 400, "ERR: missing mode");
        else {
            uint8_t mode = 0;

            if (strcmp(val, "single") == 0)
                mode = 1;
            else if (strcmp(val, "shuffle") == 0)
                mode = 2;
            audio_player_set_mode(mode);
            web_send_text(fd, 200, "OK");
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/favicon.ico") == 0) {
        web_send(fd, 204, "text/plain", "", 0);
    } else {
        web_send(fd, 404, "text/plain", "not found", 9);
    }
}

static void web_server_task(void *arg)
{
    struct sockaddr_in addr;
    int srv;
    int opt = 1;

    (void)arg;
    srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        BK_LOGE(TAG, "socket failed\r\n");
        return;
    }
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(WEB_HTTP_PORT);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(srv, 4) != 0) {
        BK_LOGE(TAG, "http bind/listen failed\r\n");
        close(srv);
        return;
    }

    BK_LOGI(TAG, "http server ready: http://%s/\r\n", WEB_AP_IP);
    while (1) {
        int fd = accept(srv, NULL, NULL);

        if (fd < 0) {
            rtos_delay_milliseconds(20);
            continue;
        }
        web_handle_client(fd);
        close(fd);
    }
}

void web_control_init(void)
{
    bk_err_t ret;

    wifi_prov_init();
    // 网页服务固定到 CPU1，避免 HTTP 处理阻塞 CPU0 的软件 PWM 中断
    ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "web_srv",
                                   web_server_task, 6144, NULL);
    if (ret != BK_OK)
        BK_LOGE(TAG, "create web task failed, ret=%d\r\n", ret);
}
