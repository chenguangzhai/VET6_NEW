/**
  * @file    can_tja1050.c
  * @brief   CAN1（重映射 3：PD0=RX、PD1=TX，TJA1050 收发器）标准外设库驱动
  *
  * 时序参数：APB1=36MHz，Prescaler=4，BS1=15tq、BS2=2tq、SJW=1tq：
  *           位时间 = 4 * (1 + 15 + 2) / 36MHz = 500kbps；
  * 过滤器：  过滤器 0 配成 32 位掩码模式、全 0 = 接收所有标准帧，进 FIFO0；
  * 工作方式：只做轮询收发，不启用 CAN 中断；主循环按需调用 CAN_PollStd。
  */
#include "can_tja1050.h"
#include "board.h"
#include "board_config.h"

#include <string.h>

/**
  * 函    数：初始化 CAN1（500kbps，PD0=RX / PD1=TX），过滤器全收
  * 参    数：无
  * 返 回 值：0 成功，-1 进入/退出初始化模式超时
  * 注    意：GPIO_PinRemapConfig(GPIO_Remap2_CAN1) 对应 CAN1 重映射 3 的 PD0/PD1；
  *           CAN_Init 内部等待 INAK 已带超时，失败返回 CAN_InitStatus_Failed。
  */
int CAN_BusInit(void)
{
    GPIO_InitTypeDef gpio;
    CAN_InitTypeDef can;
    CAN_FilterInitTypeDef filter;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOD | RCC_APB2Periph_AFIO, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_CAN1, ENABLE);

    GPIO_PinRemapConfig(GPIO_Remap2_CAN1, ENABLE);

    gpio.GPIO_Pin = CAN_RX_Pin;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(CAN_RX_GPIO_Port, &gpio);

    gpio.GPIO_Pin = CAN_TX_Pin;
    gpio.GPIO_Mode = GPIO_Mode_AF_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(CAN_TX_GPIO_Port, &gpio);

    CAN_DeInit(CAN1);
    CAN_StructInit(&can);
    can.CAN_ABOM = ENABLE;
    can.CAN_Mode = CAN_Mode_Normal;
    can.CAN_SJW = CAN_SJW_1tq;
    can.CAN_BS1 = CAN_BS1_15tq;
    can.CAN_BS2 = CAN_BS2_2tq;
    can.CAN_Prescaler = 4U;       /* 36MHz / (4 * (1 + 15 + 2)) = 500kbps */
    if (CAN_Init(CAN1, &can) == CAN_InitStatus_Failed)
    {
        return -1;
    }

    filter.CAN_FilterNumber = 0U;
    filter.CAN_FilterMode = CAN_FilterMode_IdMask;
    filter.CAN_FilterScale = CAN_FilterScale_32bit;
    filter.CAN_FilterIdHigh = 0U;
    filter.CAN_FilterIdLow = 0U;
    filter.CAN_FilterMaskIdHigh = 0U;
    filter.CAN_FilterMaskIdLow = 0U;
    filter.CAN_FilterFIFOAssignment = CAN_Filter_FIFO0;
    filter.CAN_FilterActivation = ENABLE;
    CAN_FilterInit(&filter);

    return 0;
}

/**
  * 函    数：发送一帧 11 位标准 CAN 数据帧
  * 参    数：std_id 标准帧 ID（0~0x7FF）；data 数据指针；len 数据长度（0~8）
  * 返 回 值：0 = 已成功发到总线；-1 = 参数/无空邮箱/发送错误或超时
  * 注    意：最多等 50ms 发送完成，避免 TJA1050 没有 ACK 时一直卡住主循环。
  */
int CAN_SendStd(uint16_t std_id, const uint8_t *data, uint8_t len)
{
    CanTxMsg msg;
    uint8_t mailbox;
    uint32_t t0;
    uint8_t status;

    if ((data == NULL) || (len > 8U))
    {
        return -1;
    }
    msg.StdId = std_id;
    msg.ExtId = 0U;
    msg.IDE = CAN_Id_Standard;
    msg.RTR = CAN_RTR_Data;
    msg.DLC = len;
    memset(msg.Data, 0, sizeof(msg.Data));
    memcpy(msg.Data, data, len);

    mailbox = CAN_Transmit(CAN1, &msg);
    if (mailbox == CAN_TxStatus_NoMailBox)
    {
        return -1;
    }

    t0 = Board_Millis();
    status = CAN_TransmitStatus(CAN1, mailbox);
    while (status == CAN_TxStatus_Pending)
    {
        if ((Board_Millis() - t0) >= 50U)
        {
            return -1;
        }
        status = CAN_TransmitStatus(CAN1, mailbox);
    }
    return (status == CAN_TxStatus_Ok) ? 0 : -1;
}

/**
  * 函    数：从 CAN1 FIFO0 非阻塞取一帧标准帧
  * 参    数：std_id 返回帧 ID（可为 NULL）；data 返回最多 8 字节数据（可为 NULL）；
  *           len 返回数据长度（可为 NULL）
  * 返 回 值：1 = 读到一帧；0 = FIFO0 为空
  * 注    意：读到后立即释放 FIFO0 报文；data 缓冲至少 8 字节。
  */
int CAN_PollStd(uint16_t *std_id, uint8_t *data, uint8_t *len)
{
    CanRxMsg msg;

    if (CAN_MessagePending(CAN1, CAN_FIFO0) == 0U)
    {
        return 0;
    }
    CAN_Receive(CAN1, CAN_FIFO0, &msg);
    if (std_id != NULL)
    {
        *std_id = msg.StdId;
    }
    if (len != NULL)
    {
        *len = msg.DLC;
    }
    if (data != NULL)
    {
        memcpy(data, msg.Data, 8U);
    }
    return 1;
}
