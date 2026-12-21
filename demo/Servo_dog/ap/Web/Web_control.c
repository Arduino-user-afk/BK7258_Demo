/*
 * 机器狗网页控制：
 *   1. 启动 SoftAP 热点 bk7258_web，默认地址 192.168.4.1；
 *   2. 内置 HTTP 服务：/ 返回控制页面，/api/cmd 执行终端命令，
 *      /api/fix 保存四路舵机偏差，/api/state 查询状态，/api/log 获取终端日志；
 *   3. 网页可控制动作、表情、set_angle、fix_1~fix_4 校准，并带串口终端。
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
"<div class='card'><div class='hotspot'>热点：<b>bk7258_web</b>　地址：<b>192.168.4.1</b>　<span id='status'>状态加载中...</span></div></div>"
"<div class='card'><h3>动作</h3><div class='row'>"
"<button data-a='0'>0 放松趴下</button><button data-a='1'>1 坐下</button>"
"<button data-a='2'>2 站立</button><button data-a='3'>3 趴下</button>"
"<button data-a='4'>4 前进</button><button data-a='5'>5 后退</button>"
"<button data-a='6'>6 左转</button><button data-a='7'>7 右转</button>"
"<button data-a='8'>8 摇摆</button><button class='stop' id='btnStop'>停止</button>"
"</div><h3>表情</h3><div class='row'>"
"<button class='face' data-f='0'>0 睡觉</button><button class='face' data-f='1'>1 瞪大眼</button>"
"<button class='face' data-f='2'>2 快乐</button><button class='face' data-f='3'>3 狂热</button>"
"<button class='face' data-f='4'>4 非常快乐</button><button class='face' data-f='5'>5 眼睛</button>"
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
"async function loadState(syncFix){try{var s=JSON.parse(await api('/api/state'));"
"var an=s.action<=8?['放松趴下','坐下','站立','趴下','前进','后退','左转','右转','摇摆'][s.action]:'空闲';"
"var fn=['睡觉','瞪大眼','快乐','狂热','非常快乐','眼睛'][s.face]||'未知';"
"document.getElementById('status').textContent='动作:'+an+' 表情:'+fn+' 偏差:'+s.fix.join(',');"
"if(syncFix)for(var i=0;i<4;i++)document.getElementById('f'+(i+1)).value=s.fix[i];}catch(e){}}"
"async function refreshLog(){try{var t=await api('/api/log');var e=document.getElementById('term');e.textContent=t;e.scrollTop=e.scrollHeight;}catch(e){}}"
"loadState(true);refreshLog();setInterval(refreshLog,800);setInterval(function(){loadState(false);},1500);"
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

static void web_handle_client(int fd)
{
    struct timeval tv = {2, 0};
    int total;
    int header_end;
    int content_len = 0;
    char method[8] = {0};
    char path[128] = {0};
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
    sscanf(s_req, "%7s %127s", method, path);
    *end = '\0';
    body = s_req + header_end;
    body_len = (total > header_end) ? (size_t)(total - header_end) : 0;
    body[body_len] = '\0';

    if (strcmp(method, "GET") == 0 && (strcmp(path, "/") == 0 ||
                                       strcmp(path, "/index.html") == 0)) {
        web_send(fd, 200, "text/html; charset=utf-8", s_index_html, strlen(s_index_html));
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/log") == 0) {
        web_send(fd, 200, "text/plain; charset=utf-8", s_web_log, s_web_log_len);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/state") == 0) {
        uint16_t action, face;
        int16_t fix[4];
        char json[192];

        dog_ctrl_get_state(&action, &face, fix);
        snprintf(json, sizeof(json),
                 "{\"action\":%u,\"face\":%u,\"fix\":[%d,%d,%d,%d]}",
                 (unsigned int)action, (unsigned int)face,
                 fix[0], fix[1], fix[2], fix[3]);
        web_send(fd, 200, "application/json", json, strlen(json));
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/cmd") == 0) {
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

        trim_tail(body);
        snprintf(cmd, sizeof(cmd), "fix %s", body);
        web_log_append("> ");
        web_log_append(cmd);
        web_log_append("\n");
        dog_ctrl_exec(cmd, out, sizeof(out));
        web_log_append(out);
        web_log_append("\n");
        web_send(fd, 200, "text/plain; charset=utf-8", out, strlen(out));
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

static void web_ap_start(void)
{
    wifi_ap_config_t ap = WIFI_DEFAULT_AP_CONFIG();
    netif_ip4_config_t ip;
    bk_err_t ret;

    memset(&ip, 0, sizeof(ip));
    snprintf(ip.ip, sizeof(ip.ip), "%s", WEB_AP_IP);
    snprintf(ip.mask, sizeof(ip.mask), "%s", WEB_AP_MASK);
    snprintf(ip.gateway, sizeof(ip.gateway), "%s", WEB_AP_IP);
    snprintf(ip.dns, sizeof(ip.dns), "%s", WEB_AP_IP);
    ret = bk_netif_set_ip4_config(NETIF_IF_AP, &ip);
    if (ret != BK_OK)
        BK_LOGE(TAG, "set ap ip failed, ret=%d\r\n", ret);

    memset(ap.ssid, 0, sizeof(ap.ssid));
    memset(ap.password, 0, sizeof(ap.password));
    strncpy(ap.ssid, WEB_AP_SSID, sizeof(ap.ssid) - 1);
    ap.security = WIFI_SECURITY_NONE;
    ap.channel = 1;
    ap.max_con = 4;

    ret = bk_wifi_ap_set_config(&ap);
    if (ret == BK_OK)
        ret = bk_wifi_ap_start();
    if (ret == BK_OK)
        BK_LOGI(TAG, "softap started: ssid=%s ip=%s\r\n", WEB_AP_SSID, WEB_AP_IP);
    else
        BK_LOGE(TAG, "softap start failed, ret=%d\r\n", ret);
}

void web_control_init(void)
{
    bk_err_t ret;

    web_ap_start();
    // 网页服务固定到 CPU1，避免 HTTP 处理阻塞 CPU0 的软件 PWM 中断
    ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "web_srv",
                                   web_server_task, 6144, NULL);
    if (ret != BK_OK)
        BK_LOGE(TAG, "create web task failed, ret=%d\r\n", ret);
}
