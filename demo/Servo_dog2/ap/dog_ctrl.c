/*
 * 机器狗动作、表情和校准控制。
 * 定义动作编号、默认表情对应关系和文本命令解析。
 */
#include "dog_ctrl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <components/log.h>
#include <os/os.h>
#include "armstar.h"

#include "Servo.h"
#include "ServoDog_config.h"
#include "emotion_config.h"
#include "calibration.h"

#define TAG "servo_dog"

static const char *const s_action_names[] = {
    "Action_relaxed_getdowm",
    "Action_sit",
    "Action_upright",
    "Action_getdowm",
    "Action_advance",
    "Action_back",
    "Action_Lrotation",
    "Action_Rrotation",
    "Action_Swing",
    "Action_waving",
};

static const char *const s_face_names[] = {
    "Face_sleep",
    "Face_stare",
    "Face_happy",
    "Face_mania",
    "Face_very_happy",
    "Face_eyes",
    "Face_clock",
};

/* 动作 0~9 对应的默认表情 */
static const uint8_t s_action_face[] = {0, 1, 5, 1, 2, 2, 2, 2, 4, 2};

/* 记录最近一次 set_angle 请求，保存 fix 后可立即重新输出以便观察校准效果 */
static uint8_t s_last_angles[4];
static bool s_have_last_angles;
static volatile uint32_t s_last_activity_ms;
static volatile bool s_action_active;

static void sync_activity_cache(void)
{
    if (SCB->CLIDR & SCB_CLIDR_DC_Msk) {
        uint32_t line = (uint32_t)&s_last_activity_ms & ~0x1FU;

        SCB_CleanInvalidateDCache_by_Addr((uint32_t *)line, 32);
        line = (uint32_t)&s_action_active & ~0x1FU;
        SCB_CleanInvalidateDCache_by_Addr((uint32_t *)line, 32);
    }
}

static void dog_ctrl_mark_action(void)
{
    sync_activity_cache();
    s_action_active = true;
    s_last_activity_ms = rtos_get_time();
    sync_activity_cache();
}

void dog_ctrl_init(void)
{
    s_last_activity_ms = rtos_get_time();
    sync_activity_cache();
}

uint32_t dog_ctrl_last_activity_ms(void)
{
    sync_activity_cache();
    return s_last_activity_ms;
}

void dog_ctrl_action_complete(uint16_t seq, uint16_t mode)
{
    action_ctrl_sync();
    if (Action_Seq != seq || Action_Mode != mode)
        return;

    sync_activity_cache();
    s_action_active = false;
    s_last_activity_ms = rtos_get_time();
    sync_activity_cache();

    // 命令可能在完成状态写回期间到达，保留新动作的执行标志。
    action_ctrl_sync();
    if (Action_Seq != seq || Action_Mode != mode) {
        sync_activity_cache();
        s_action_active = true;
        sync_activity_cache();
    }
}

bool dog_ctrl_action_active(void)
{
    sync_activity_cache();
    return s_action_active;
}

static void dog_ctrl_mark_activity(void)
{
    sync_activity_cache();
    s_last_activity_ms = rtos_get_time();
    sync_activity_cache();
}

static void dog_out(char *out, size_t out_size, const char *text)
{
    if (out && out_size > 0)
        snprintf(out, out_size, "%s", text);
}

bool dog_ctrl_set_action(uint32_t id, char *out, size_t out_size)
{
    if (id > 9) {
        dog_out(out, out_size, "ERR: action must be 0~9");
        return false;
    }

    Action_Mode = (uint16_t)id;
    dog_ctrl_mark_action();
    Action_Seq++;
    Face_Mode = s_action_face[id];
    action_ctrl_sync();
    Face_Config();
    if (out && out_size > 0) {
        snprintf(out, out_size, "OK action=%u (%s), face=%u (%s)",
                 (unsigned int)id, s_action_names[id],
                 (unsigned int)Face_Mode, s_face_names[Face_Mode]);
    }
    BK_LOGI(TAG, "action %u (%s), face %u (%s)\r\n",
            (unsigned int)id, s_action_names[id],
            (unsigned int)Face_Mode, s_face_names[Face_Mode]);
    return true;
}

bool dog_ctrl_set_face(uint32_t id, char *out, size_t out_size)
{
    if (id > 6) {
        dog_out(out, out_size, "ERR: face must be 0~6");
        return false;
    }

    Face_Mode = (uint16_t)id;
    dog_ctrl_mark_activity();
    Face_Config();
    if (out && out_size > 0)
        snprintf(out, out_size, "OK face=%u (%s)", (unsigned int)id, s_face_names[id]);
    BK_LOGI(TAG, "face %u (%s)\r\n", (unsigned int)id, s_face_names[id]);
    return true;
}

bool dog_ctrl_stop(char *out, size_t out_size)
{
    Action_Mode = ACTION_MODE_STOP;   // 主循环退出动作后关闭 PWM
    dog_ctrl_mark_action();
    Action_Seq++;
    action_ctrl_sync();
    dog_out(out, out_size, "OK action stopped");
    BK_LOGI(TAG, "action stopped\r\n");
    return true;
}

bool dog_ctrl_status(char *out, size_t out_size)
{
    int16_t fix[4];
    char action[64];

    servo_calib_get(fix);
    action_ctrl_sync();
    if (Action_Mode <= 9) {
        snprintf(action, sizeof(action), "action=%u (%s)",
                 (unsigned int)Action_Mode, s_action_names[Action_Mode]);
    } else {
        snprintf(action, sizeof(action), "action=idle");
    }
    if (out && out_size > 0) {
        snprintf(out, out_size, "%s, face=%u (%s), fix=%d %d %d %d",
                 action, (unsigned int)Face_Mode,
                 (Face_Mode <= 6) ? s_face_names[Face_Mode] : "unknown",
                 fix[0], fix[1], fix[2], fix[3]);
    }
    return true;
}

bool dog_ctrl_list(char *out, size_t out_size)
{
    size_t used = 0;

    if (!out || out_size == 0)
        return true;

    out[0] = '\0';
    used += (size_t)snprintf(out + used, out_size - used, "actions:");
    for (uint8_t i = 0; i < sizeof(s_action_names) / sizeof(s_action_names[0]); i++) {
        if (used + 1 >= out_size)
            break;
        used += (size_t)snprintf(out + used, out_size - used, " %u=%s", (unsigned int)i,
                                 s_action_names[i]);
    }
    if (used + 1 < out_size)
        used += (size_t)snprintf(out + used, out_size - used, "\nfaces:");
    for (uint8_t i = 0; i < sizeof(s_face_names) / sizeof(s_face_names[0]); i++) {
        if (used + 1 >= out_size)
            break;
        used += (size_t)snprintf(out + used, out_size - used, " %u=%s", (unsigned int)i,
                                 s_face_names[i]);
    }
    return true;
}

bool dog_ctrl_set_angles(const uint8_t angles[4], char *out, size_t out_size)
{
    int16_t fix[4];

    if (!angles)
        return false;

    // 先停掉当前动作，等动作函数退出后再写角度，避免被主循环覆盖
    Action_Mode = ACTION_MODE_IDLE;
    dog_ctrl_mark_activity();
    action_ctrl_sync();
    rtos_delay_milliseconds(220);   // 覆盖 SpeedDelay=200ms 的最长一步
    servo_calib_sync();
    servo_resume();
    Servo_Angle1(angles[0] + fix_1);
    Servo_Angle2(angles[1] + fix_2);
    Servo_Angle3(angles[2] + fix_3);
    Servo_Angle4(angles[3] + fix_4);
    memcpy(s_last_angles, angles, sizeof(s_last_angles));
    s_have_last_angles = true;
    // 等舵机到位后关闭 PWM，避免设置角度后一直输出造成抖动
    servo_hold_then_stop(1500);

    servo_calib_get(fix);
    if (out && out_size > 0) {
        snprintf(out, out_size,
                 "OK set_angle %u %u %u %u (fix %d %d %d %d => %d %d %d %d)",
                 (unsigned int)angles[0], (unsigned int)angles[1],
                 (unsigned int)angles[2], (unsigned int)angles[3],
                 fix[0], fix[1], fix[2], fix[3],
                 servo_calib_apply(0, angles[0]), servo_calib_apply(1, angles[1]),
                 servo_calib_apply(2, angles[2]), servo_calib_apply(3, angles[3]));
    }
    BK_LOGI(TAG, "angle set: %u %u %u %u\r\n",
            (unsigned int)angles[0], (unsigned int)angles[1],
            (unsigned int)angles[2], (unsigned int)angles[3]);
    return true;
}

bool dog_ctrl_set_fix(const int16_t fix[4], char *out, size_t out_size)
{
    if (!fix || servo_calib_save(fix) != BK_OK) {
        dog_out(out, out_size, "ERR: save fix failed, range -90~90");
        return false;
    }
    dog_ctrl_mark_activity();

    // 如果当前停在 set_angle 状态，立即用新偏差重新输出一次，方便网页直接看到修正效果
    action_ctrl_sync();
    bool reapplied = (s_have_last_angles && Action_Mode == ACTION_MODE_IDLE);
    if (reapplied) {
        servo_calib_sync();
        servo_resume();
        Servo_Angle1(s_last_angles[0] + fix_1);
        Servo_Angle2(s_last_angles[1] + fix_2);
        Servo_Angle3(s_last_angles[2] + fix_3);
        Servo_Angle4(s_last_angles[3] + fix_4);
        // 等舵机到位后关闭 PWM，避免保存偏差后持续输出抖动
        servo_hold_then_stop(1500);
    }

    if (out && out_size > 0) {
        snprintf(out, out_size, "OK fix saved: %d %d %d %d (reapplied=%s)",
                 fix[0], fix[1], fix[2], fix[3],
                 reapplied ? "yes" : "no");
    }
    return true;
}

void dog_ctrl_get_state(uint16_t *action, uint16_t *face, int16_t fix[4])
{
    action_ctrl_sync();
    if (action)
        *action = Action_Mode;
    if (face)
        *face = Face_Mode;
    servo_calib_get(fix);
}

/* ---------- 文本命令解析 ---------- */

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

static const char *next_token(const char *p, char *tok, size_t tok_size, const char **next)
{
    size_t n = 0;

    p = skip_ws(p);
    if (*p == '\0') {
        tok[0] = '\0';
        *next = p;
        return NULL;
    }
    while (*p != '\0' && *p != ' ' && *p != '\t' && n + 1 < tok_size)
        tok[n++] = *p++;
    tok[n] = '\0';
    *next = p;
    return tok;
}

static bool parse_u32(const char *tok, uint32_t maximum, uint32_t *value)
{
    char *end = NULL;
    unsigned long v;

    if (!tok || tok[0] == '\0' || tok[0] == '-')
        return false;
    v = strtoul(tok, &end, 10);
    if (end == tok || *end != '\0' || v > maximum)
        return false;
    *value = (uint32_t)v;
    return true;
}

static bool parse_angles_text(const char *p, uint8_t angles[4])
{
    uint8_t count = 0;

    while (*p != '\0' && count < 4) {
        char *end = NULL;
        unsigned long v;

        while (*p == ' ' || *p == '\t' || *p == ',' || *p == '(' || *p == ')')
            p++;
        if (*p == '\0')
            break;
        v = strtoul(p, &end, 10);
        if (end == p || v > 180)
            return false;
        if (*end != '\0' && *end != ' ' && *end != '\t' && *end != ',' &&
            *end != ')' && *end != '(')
            return false;
        angles[count++] = (uint8_t)v;
        p = end;
    }
    return count == 4;
}

static bool parse_fix_text(const char *p, int16_t fix[4])
{
    uint8_t count = 0;

    while (*p != '\0' && count < 4) {
        char *end = NULL;
        long v;

        while (*p == ' ' || *p == '\t' || *p == ',' || *p == '(' || *p == ')')
            p++;
        if (*p == '\0')
            break;
        v = strtol(p, &end, 10);
        if (end == p || v < -90 || v > 90)
            return false;
        if (*end != '\0' && *end != ' ' && *end != '\t' && *end != ',' &&
            *end != ')' && *end != '(')
            return false;
        fix[count++] = (int16_t)v;
        p = end;
    }
    return count == 4;
}

bool dog_ctrl_exec(const char *cmd, char *out, size_t out_size)
{
    char tok1[16], tok2[16], tok3[16];
    const char *p;
    const char *next;
    uint32_t id;
    uint8_t angles[4];
    int16_t fix[4];

    if (!cmd || !out || out_size == 0)
        return false;
    out[0] = '\0';
    p = skip_ws(cmd);

    if (!next_token(p, tok1, sizeof(tok1), &next)) {
        dog_out(out, out_size, "ERR: empty command");
        return false;
    }
    // 串口终端里可能带 ap_cmd 前缀，这里兼容一下
    if (strcmp(tok1, "ap_cmd") == 0) {
        p = skip_ws(next);
        if (!next_token(p, tok1, sizeof(tok1), &next)) {
            dog_out(out, out_size, "ERR: empty command");
            return false;
        }
    }

    if (strcmp(tok1, "dog") == 0) {
        if (!next_token(next, tok2, sizeof(tok2), &next)) {
            dog_out(out, out_size, "ERR: usage dog action|face|stop|status|list");
            return false;
        }
        if (strcmp(tok2, "stop") == 0)
            return dog_ctrl_stop(out, out_size);
        if (strcmp(tok2, "pwm") == 0) {
            if (!next_token(next, tok3, sizeof(tok3), &next)) {
                dog_out(out, out_size, "ERR: usage dog pwm off|on");
                return false;
            }
            if (strcmp(tok3, "off") == 0) {
                // 交给主循环在当前动作退出后关闭 PWM，避免动作继续写角度时又自动恢复
                Action_Mode = ACTION_MODE_STOP;
                Action_Seq++;
                action_ctrl_sync();
                dog_out(out, out_size, "OK pwm off");
                return true;
            }
            if (strcmp(tok3, "on") == 0) {
                Action_Mode = ACTION_MODE_IDLE;
                Action_Seq++;
                action_ctrl_sync();
                servo_resume();
                dog_out(out, out_size, "OK pwm on");
                return true;
            }
            dog_out(out, out_size, "ERR: usage dog pwm off|on");
            return false;
        }
        if (strcmp(tok2, "status") == 0)
            return dog_ctrl_status(out, out_size);
        if (strcmp(tok2, "list") == 0)
            return dog_ctrl_list(out, out_size);
        if (!next_token(next, tok3, sizeof(tok3), &next) ||
            !parse_u32(tok3, 9, &id)) {
            dog_out(out, out_size, "ERR: usage dog action <0-9>|face <0-6>");
            return false;
        }
        if (strcmp(tok2, "action") == 0)
            return dog_ctrl_set_action(id, out, out_size);
        if (strcmp(tok2, "face") == 0)
            return dog_ctrl_set_face(id, out, out_size);
    } else if (strcmp(tok1, "set_angle") == 0) {
        if (!parse_angles_text(next, angles)) {
            dog_out(out, out_size, "ERR: usage set_angle <a1> <a2> <a3> <a4>, 0~180");
            return false;
        }
        return dog_ctrl_set_angles(angles, out, out_size);
    } else if (strcmp(tok1, "fix") == 0) {
        if (parse_fix_text(next, fix))
            return dog_ctrl_set_fix(fix, out, out_size);
        dog_ctrl_status(out, out_size);
        return true;
    } else if (strcmp(tok1, "face") == 0) {
        if (!next_token(next, tok2, sizeof(tok2), &next) || !parse_u32(tok2, 6, &id)) {
            dog_out(out, out_size, "ERR: usage face <0-6>");
            return false;
        }
        return dog_ctrl_set_face(id, out, out_size);
    }

    dog_out(out, out_size, "ERR: unknown command");
    return false;
}
