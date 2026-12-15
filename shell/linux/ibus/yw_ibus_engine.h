/**
 ******************************************************************************
 * @file    yw_ibus_engine.h
 * @brief   一苇原生极薄 IBus 引擎（IBusEngine GObject 子类，单线程 GMainLoop，0 轮询）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_IBUS_ENGINE_H
#define YW_IBUS_ENGINE_H

#include <ibus.h>
#include <dm/type.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define YW_TYPE_IBUS_ENGINE (yw_ibus_engine_get_type())

GType yw_ibus_engine_get_type(void);

/* 进程级共享 UDS IPC 客户端生命周期（挂入默认 GLib GMainContext，空载 0 定时轮询） */
int yw_ibus_ipc_global_init(dm_in const char *pcEndpoint);
void yw_ibus_ipc_global_fini(void);

#ifdef __cplusplus
}
#endif

#endif /* YW_IBUS_ENGINE_H */
