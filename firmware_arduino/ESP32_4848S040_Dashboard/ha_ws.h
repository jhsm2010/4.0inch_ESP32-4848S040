#pragma once
#include <stdint.h>

// HA WebSocket 实时推送（subscribe_entities 增量事件），移植自 T5_Dashboard。
// 自实现裸 TCP WebSocket 客户端：2.0.14-cn 核心下 WebSockets 库握手异常，裸读写可靠。
void     haWsLoop();
void     haWsRestart();
void     haWsClose();      // 断开并释放 TLS 缓冲（实体异步拉取前腾出内部堆）
bool     haWsLive();
bool     haWsAuthBlocked();   // 服务器 403/401 或令牌无效：REST 兜底也暂停，避免刷爆 HA
uint32_t haWsEvents();
void     haWsToggle(const char *entity);   // call_service switch.toggle
void     haWsClimate(const char *entity, const char *service, const char *dataJson);  // climate.* 服务（WS 优先 REST 兜底）
const char *haWsDebug();
// 当前生效端点（主/备自动切换），REST 兜底共用
const char *haWsHost();
uint16_t    haWsPort();
bool        haWsTls();