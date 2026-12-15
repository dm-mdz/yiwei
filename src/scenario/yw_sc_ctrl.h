/**
 ******************************************************************************
 * @file    yw_sc_ctrl.h
 * @brief   配置、专名热词、模型管理与自动更新统一控制面 IPC 场景契约（0x0301..0x0505）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */
#ifndef YW_SC_CTRL_H
#define YW_SC_CTRL_H

#include <dm/type.h>
#include "../service/yw_asr_svc.h"
#include "../service/yw_cfg.h"
#include "../service/yw_dict_meta.h"
#include "../service/yw_hotword.h"
#include "../service/yw_manifest.h"
#include "../service/yw_updater.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* 词库模式变更回调（由 daemon.c 桥接至 IME 场景，严禁场景间直接互调） */
typedef void (*yw_dict_kind_changed_cb)(dm_in yw_dict_kind_et eKind, dm_io void *pvUser);

/* 全局配置项变更回调（由 daemon.c 桥接至 voice/llm/manifest 服务，严禁场景间互调） */
typedef void (*yw_cfg_changed_cb)(dm_in uint16 u16SubOp, dm_in const yw_cfg_st *pstCfg,
                                  dm_io void *pvUser);

/* 不透明控制面场景实例句柄 */
typedef struct yw_sc_ctrl yw_sc_ctrl_t;

/* 统一控制面场景装配参数（配置/热词 + 模型管理 + 自动更新） */
typedef struct yw_sc_ctrl_opt
{
  const char *pcCfgPath;                   /* config.json 落盘路径 */
  const char *pcDictMetaPath;              /* dict_meta.json 落盘路径 */
  yw_cfg_st *pstCfg;                       /* 借用：全局配置（主线程持有） */
  yw_dict_meta_st *pstDictMeta;            /* 借用：词库元数据（主线程持有） */
  yw_hotword_t *pstHotword;                /* 可选借用：专名保护表单真相源 */
  yw_dict_kind_changed_cb pfOnDictChanged; /* 可选：词库模式变更桥接回调 */
  void *pvDictUser;                        /* 词库回调透传上下文 */
  yw_cfg_changed_cb pfOnCfgChanged;        /* 可选：配置更新桥接回调 */
  void *pvCfgUser;                         /* 配置回调透传上下文 */
  yw_manifest_t *pstManifest;              /* 借用：模型安全清单管理器 */
  yw_asr_svc_t *pstAsr;                    /* 借用：串行 ASR 服务（M-02 安全删模型） */
  yw_updater_t *pstUpdater;                /* 借用：自动更新服务实例 */
} yw_sc_ctrl_opt_st;

/* 创建统一控制面场景并注册 0x0301..0x0305、0x0401..0x0405、0x0501..0x0505 路由 */
int yw_sc_ctrl_create(dm_in const yw_sc_ctrl_opt_st *pstOpt, dm_out yw_sc_ctrl_t **ppstOut);

/* 销毁控制面场景（允许 NULL） */
void yw_sc_ctrl_destroy(dm_io yw_sc_ctrl_t *pstSc);

/* 编码并广播 YW_TOPIC_UPDATER_STATE（供 daemon 桥接 yw_updater 状态回调） */
void yw_sc_ctrl_emit_updater_state(dm_io yw_sc_ctrl_t *pstSc, dm_in const yw_upd_info_st *pstInfo);

#ifdef __cplusplus
}
#endif

#endif /* YW_SC_CTRL_H */
