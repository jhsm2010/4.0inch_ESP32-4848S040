#pragma once
void cfgLoad();
void cfgSave();
void webCfgBegin();
void webCfgLoop();
bool webCfgRebootPending();
bool webCfgWifiRestart();
bool webCfgEntBusy();   // 实体异步拉取进行中：主循环应暂停 HA WS/天气/REST，避免并发 TLS 争用