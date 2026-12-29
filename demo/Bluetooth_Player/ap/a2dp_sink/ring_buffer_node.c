/*
 * 编码帧节点环形缓存
 *
 * 每个节点固定长度 node_len 字节，前 2 字节保存实际数据长度（uint16_t），
 * 后面存放一帧 SBC 编码数据。用于把蓝牙回调投递的 A2DP 数据包
 * 与扬声器解码任务解耦，避免编码数据在解码前被覆盖。
 */
#include <string.h>
#include "ring_buffer_node.h"
#include "components/log.h"
#include <os/mem.h>
#define TAG "a2dp_sink_rb"

#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)
#define LOGD(...) BK_LOGD(TAG, ##__VA_ARGS__)

/*
 * 初始化节点环形缓存。
 * rbn：缓存上下文；address：缓存内存首地址；node_len：单节点字节数；
 * nodes：节点总数。
 * 初始化后 rp/wp 都指向 0，表示空缓存。
 */
void ring_buffer_node_init(RingBufferNodeContext *rbn, uint8_t *address, uint32_t node_len, uint32_t nodes)
{
    rbn->address  = address;
    rbn->node_len = node_len;
    rbn->node_num = nodes;
    rbn->rp       = 0;
    rbn->wp       = 0;
}

/*
 * 反初始化节点环形缓存。
 * 缓存内存由调用者单独释放，这里只占位保持接口对称。
 */
void ring_buffer_node_deinit(RingBufferNodeContext *rbn)
{

}

/*
 * 清空节点环形缓存：丢弃所有未读节点。
 * rbn：缓存上下文；副作用是 rp/wp 归零。
 */
void ring_buffer_node_clear(RingBufferNodeContext *rbn)
{
    rbn->rp = 0;
    rbn->wp = 0;
}

/*
 * 获取当前已填充（可读）节点数。
 * 返回值：缓存内待处理节点数量。
 */
uint32_t ring_buffer_node_get_fill_nodes(RingBufferNodeContext *rbn)
{
    return rbn->wp >= rbn->rp ? rbn->wp - rbn->rp : rbn->node_num - rbn->rp + rbn->wp;
}

/*
 * 获取可写空闲节点数。
 * 返回值：剩余可写节点数；环形缓存保留 1 个空节点用于区分空/满，
 * 所以实际可用数为 free_nodes - 1。
 */
uint32_t ring_buffer_node_get_free_nodes(RingBufferNodeContext *rbn)
{
    uint32_t free_nodes = rbn->wp >= rbn->rp ? rbn->node_num - rbn->wp + rbn->rp : rbn->rp - rbn->wp;

    return free_nodes > 0 ? free_nodes - 1 : 0;
}

/*
 * 读取当前节点并推进读指针（先取后推进）。
 * 返回值：当前读节点的内存指针；调用者需自行保证该节点空间足够。
 */
uint8_t *ring_buffer_node_get_read_node(RingBufferNodeContext *rbn)
{
    uint8_t *node = rbn->address + rbn->node_len * rbn->rp;

    if (++rbn->rp >= rbn->node_num)
    {
        rbn->rp = 0;
    }

    return node;
}

/*
 * 获取当前写节点并推进写指针。
 * 返回值：当前可写节点的内存指针。
 */
uint8_t *ring_buffer_node_get_write_node(RingBufferNodeContext *rbn)
{
    uint8_t *node = rbn->address + rbn->node_len * rbn->wp;

    if (++rbn->wp >= rbn->node_num)
    {
        rbn->wp = 0;
    }

    return node;
}

/*
 * 向环形缓存写入一个节点。
 * rbn：缓存上下文；data：SBC 帧数据；len：数据长度（字节）。
 * 返回值：固定返回 0。
 * 节点格式：前 2 字节存 len（小端），随后存放 data。
 * 副作用：推进写指针；若数据超过节点容量会截断并打印错误。
 */
int32_t ring_buffer_node_write(RingBufferNodeContext *rbn, uint8_t *data, uint16_t len)
{
    uint8_t *node = rbn->address + rbn->node_len * rbn->wp;

    if (len > rbn->node_len - sizeof(len))
    {
        LOGE("%s write len %u > %u !!!\n", __func__,
             (unsigned int)len, (unsigned int)(rbn->node_len - sizeof(len)));
        len = rbn->node_len - sizeof(len);   // 截断到节点数据区容量，避免写坏下一个节点
    }

    os_memcpy(node, &len, sizeof(len));
    os_memcpy(node + sizeof(len), data, len);

    if (++rbn->wp >= rbn->node_num)
    {
        rbn->wp = 0;
    }

    return 0;
}

/*
 * 查看当前读节点但不推进读指针。
 * 返回值：当前读节点首地址（含 2 字节长度头）。
 * 用于解码完成后确认成功再调用 ring_buffer_node_take_read_node()。
 */
uint8_t *ring_buffer_node_peek_read_node(RingBufferNodeContext *rbn)
{
    return rbn->address + rbn->node_len * rbn->rp;
}

/*
 * 消费当前读节点并推进读指针。
 * 副作用：rp 前进 1，到达尾部后回绕到 0。
 */
void ring_buffer_node_take_read_node(RingBufferNodeContext *rbn)
{
    if (++rbn->rp >= rbn->node_num)
    {
        rbn->rp = 0;
    }
}
