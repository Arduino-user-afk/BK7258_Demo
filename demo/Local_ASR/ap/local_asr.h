#ifndef __LOCAL_ASR_H__
#define __LOCAL_ASR_H__

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 启动本地唤醒词识别任务。
 * 任务在 CPU1 上运行：初始化 ES8311 麦克风，循环采集 1 秒音频并调用
 * Edge Impulse 模型推理，识别到 4 个词条之一时通过串口打印。
 */
void local_asr_start(void);

#ifdef __cplusplus
}
#endif

#endif /* __LOCAL_ASR_H__ */
