/**
 ******************************************************************************
 * @file    yw_linux_evdev.c
 * @brief   Linux 只读 evdev 进阶语音热键监听实现（opendir 全量扫描、纯只读非独占、空载 0 定时轮询）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#define _POSIX_C_SOURCE 200809L

#include "yw_linux_evdev.h"
#include "yw_linux_ipc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <glib.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define YW_EVDEV_BITS_PER_BYTE 8u
#define YW_EVDEV_TEST_BIT(arr, bit)                                                                \
  (((arr)[(size_t)(bit) / YW_EVDEV_BITS_PER_BYTE] &                                                \
    (uint8_t)(1u << ((size_t)(bit) % YW_EVDEV_BITS_PER_BYTE))) != 0u)

typedef struct yw_evdev_slot
{
  int iFd;
  guint uWatchId;
} yw_evdev_slot_st;

struct yw_linux_evdev
{
  yw_shell_hk_fsm_st stFsm;
  yw_linux_evdev_status_st stStatus;
  yw_linux_evdev_action_cb pfOnAction;
  void *pvUser;
  uint8_t bAttachLoop;
  uint8_t au8Pad[3];
  uint32_t u32HeldMods;
  guint uHoldTimerId;
  yw_evdev_slot_st astDevs[YW_LNX_EVDEV_MAX_DEVS];
};

static int yw_evdev__is_event_name(dm_in const char *pcName)
{
  size_t uI = 5u;

  if ((NULL == pcName) || (0 != strncmp(pcName, "event", 5u)) || ('\0' == pcName[5]))
  {
    return 0;
  }
  while ('\0' != pcName[uI])
  {
    if ((pcName[uI] < '0') || (pcName[uI] > '9'))
    {
      return 0;
    }
    uI++;
  }
  return 1;
}

static int yw_evdev__fd_is_keyboard(dm_in int iFd)
{
  uint8_t au8EvBits[(EV_MAX / YW_EVDEV_BITS_PER_BYTE) + 1u];
  uint8_t au8KeyBits[(KEY_MAX / YW_EVDEV_BITS_PER_BYTE) + 1u];

  memset(au8EvBits, 0, sizeof(au8EvBits));
  memset(au8KeyBits, 0, sizeof(au8KeyBits));
  if (ioctl(iFd, EVIOCGBIT(0, sizeof(au8EvBits)), au8EvBits) < 0)
  {
    return 0;
  }
  if (!YW_EVDEV_TEST_BIT(au8EvBits, EV_KEY))
  {
    return 0;
  }
  if (ioctl(iFd, EVIOCGBIT(EV_KEY, sizeof(au8KeyBits)), au8KeyBits) < 0)
  {
    return 0;
  }
  return YW_EVDEV_TEST_BIT(au8KeyBits, KEY_RIGHTALT) ? 1 : 0;
}

static void yw_evdev__format_guidance(dm_io yw_linux_evdev_status_st *pstSt)
{
  if (NULL == pstSt)
  {
    return;
  }
  if (0u != pstSt->bAvailable)
  {
    (void)snprintf(pstSt->acGuidanceUtf8, sizeof(pstSt->acGuidanceUtf8),
                   "进阶只读热键已生效（监听 %u 个键盘设备）", (unsigned int)pstSt->u32OpenDevs);
  }
  else if (0u != pstSt->bPermDenied)
  {
    (void)snprintf(pstSt->acGuidanceUtf8, sizeof(pstSt->acGuidanceUtf8),
                   "未加入 input 组（已静默降级）。如需长按右 Alt 请执行：%s 并重新登录",
                   YW_LNX_EVDEV_GUIDANCE_CMD);
  }
  else
  {
    (void)snprintf(pstSt->acGuidanceUtf8, sizeof(pstSt->acGuidanceUtf8),
                   "当前未探测到可只读访问的物理键盘，默认使用 GNOME 快捷键 Super+Alt+V");
  }
}

static void yw_evdev__cancel_hold_timer(dm_io yw_linux_evdev_t *pstEv)
{
  if ((NULL != pstEv) && (0u != pstEv->uHoldTimerId))
  {
    (void)g_source_remove(pstEv->uHoldTimerId);
    pstEv->uHoldTimerId = 0u;
  }
}

static gboolean yw_evdev__on_hold_timeout(dm_io gpointer pvData)
{
  yw_linux_evdev_t *pstEv = (yw_linux_evdev_t *)pvData;
  yw_shell_hk_act_et eAct = YW_SHELL_HK_ACT_NONE;

  if (NULL == pstEv)
  {
    return G_SOURCE_REMOVE;
  }
  pstEv->uHoldTimerId = 0u;
  eAct = yw_linux_evdev_poll_hold(pstEv, yw_linux_mono_ms());
  if ((YW_SHELL_HK_ACT_NONE != eAct) && (NULL != pstEv->pfOnAction))
  {
    pstEv->pfOnAction(pstEv->pvUser, eAct);
  }
  return G_SOURCE_REMOVE;
}

static void yw_evdev__sync_hold_timer(dm_io yw_linux_evdev_t *pstEv)
{
  if ((NULL == pstEv) || (0u == pstEv->bAttachLoop))
  {
    return;
  }
  if ((YW_SHELL_HK_SINGLE_MOD == pstEv->stFsm.stHk.u8Kind) && (0 != pstEv->stFsm.bHkDown) &&
      (0 == pstEv->stFsm.bHkDirty) && (0 == pstEv->stFsm.bVoiceActive) &&
      (0 == pstEv->stFsm.bVoiceLocked) && (0 == pstEv->stFsm.bVoiceStopping) &&
      (0 == pstEv->stFsm.bSuppressNextUp))
  {
    if (0u == pstEv->uHoldTimerId)
    {
      guint uMs = (pstEv->stFsm.stHk.u16HoldMinMs >= YW_SHELL_HK_HOLD_MIN_LOW)
                      ? (guint)pstEv->stFsm.stHk.u16HoldMinMs
                      : (guint)YW_SHELL_HK_HOLD_DEFAULT;
      pstEv->uHoldTimerId = g_timeout_add(uMs, yw_evdev__on_hold_timeout, pstEv);
    }
  }
  else
  {
    yw_evdev__cancel_hold_timer(pstEv);
  }
}

static uint32_t yw_evdev__mod_bit_for_shell_key(dm_in uint16_t u16Key)
{
  switch (u16Key)
  {
  case YW_SHELL_KEY_LSHIFT:
  case YW_SHELL_KEY_RSHIFT:
    return YW_SHELL_MOD_SHIFT;
  case YW_SHELL_KEY_LCTRL:
  case YW_SHELL_KEY_RCTRL:
    return YW_SHELL_MOD_CTRL;
  case YW_SHELL_KEY_LALT:
  case YW_SHELL_KEY_RALT:
    return YW_SHELL_MOD_ALT;
  case YW_SHELL_KEY_LMETA:
  case YW_SHELL_KEY_RMETA:
    return YW_SHELL_MOD_META;
  default:
    return 0u;
  }
}

static int yw_evdev__is_interrupt_key(dm_in uint16_t u16Key)
{
  if ((0u == u16Key) || (YW_SHELL_KEY_RETURN == u16Key) || (YW_SHELL_KEY_ESCAPE == u16Key))
  {
    return 0;
  }
  if (0u != yw_evdev__mod_bit_for_shell_key(u16Key))
  {
    return 0;
  }
  return 1;
}

uint16_t yw_linux_evdev_map_keycode(dm_in uint16_t u16LinuxCode)
{
  static const uint16_t s_au16AlphaRow1[10] = {'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P'};
  static const uint16_t s_au16AlphaRow2[9] = {'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L'};
  static const uint16_t s_au16AlphaRow3[7] = {'Z', 'X', 'C', 'V', 'B', 'N', 'M'};

  if ((u16LinuxCode >= KEY_1) && (u16LinuxCode <= KEY_9))
  {
    return (uint16_t)('1' + (u16LinuxCode - KEY_1));
  }
  if (KEY_0 == u16LinuxCode)
  {
    return (uint16_t)'0';
  }
  if ((u16LinuxCode >= KEY_Q) && (u16LinuxCode <= KEY_P))
  {
    return s_au16AlphaRow1[u16LinuxCode - KEY_Q];
  }
  if ((u16LinuxCode >= KEY_A) && (u16LinuxCode <= KEY_L))
  {
    return s_au16AlphaRow2[u16LinuxCode - KEY_A];
  }
  if ((u16LinuxCode >= KEY_Z) && (u16LinuxCode <= KEY_M))
  {
    return s_au16AlphaRow3[u16LinuxCode - KEY_Z];
  }
  if ((u16LinuxCode >= KEY_F1) && (u16LinuxCode <= KEY_F10))
  {
    return (uint16_t)(YW_SHELL_KEY_F1 + (u16LinuxCode - KEY_F1));
  }
  if (KEY_F11 == u16LinuxCode)
  {
    return (uint16_t)(YW_SHELL_KEY_F1 + 10u);
  }
  if (KEY_F12 == u16LinuxCode)
  {
    return (uint16_t)(YW_SHELL_KEY_F1 + 11u);
  }
  if ((u16LinuxCode >= KEY_F13) && (u16LinuxCode <= KEY_F24))
  {
    return (uint16_t)(YW_SHELL_KEY_F1 + 12u + (u16LinuxCode - KEY_F13));
  }

  switch (u16LinuxCode)
  {
  case KEY_LEFTSHIFT:
    return YW_SHELL_KEY_LSHIFT;
  case KEY_RIGHTSHIFT:
    return YW_SHELL_KEY_RSHIFT;
  case KEY_CAPSLOCK:
    return YW_SHELL_KEY_CAPSLOCK;
  case KEY_LEFTALT:
    return YW_SHELL_KEY_LALT;
  case KEY_RIGHTALT:
    return YW_SHELL_KEY_RALT;
  case KEY_LEFTCTRL:
    return YW_SHELL_KEY_LCTRL;
  case KEY_RIGHTCTRL:
    return YW_SHELL_KEY_RCTRL;
  case KEY_LEFTMETA:
    return YW_SHELL_KEY_LMETA;
  case KEY_RIGHTMETA:
    return YW_SHELL_KEY_RMETA;
  case KEY_SPACE:
    return YW_SHELL_KEY_SPACE;
  case KEY_ENTER:
  case KEY_KPENTER:
    return YW_SHELL_KEY_RETURN;
  case KEY_ESC:
    return YW_SHELL_KEY_ESCAPE;
  default:
    return 0u;
  }
}

static void yw_evdev__scan_dir(dm_in const char *pcInputDir, dm_io yw_linux_evdev_t *pstEv,
                               dm_out yw_linux_evdev_status_st *pstStatus)
{
  const char *pcDir =
      ((NULL != pcInputDir) && ('\0' != pcInputDir[0])) ? pcInputDir : "/dev/input";
  DIR *pstDir = NULL;
  struct dirent *pstEnt = NULL;

  memset(pstStatus, 0, sizeof(*pstStatus));
  pstDir = opendir(pcDir);
  if (NULL == pstDir)
  {
    if ((EACCES == errno) || (EPERM == errno))
    {
      pstStatus->bPermDenied = 1u;
      pstStatus->u32PermDeniedCount = 1u;
    }
    yw_evdev__format_guidance(pstStatus);
    return;
  }

  while (NULL != (pstEnt = readdir(pstDir)))
  {
    char acPath[320];
    int iWr = 0;
    int iFd = -1;

    if (0 == yw_evdev__is_event_name(pstEnt->d_name))
    {
      continue;
    }
    pstStatus->u32ScannedNodes++;
    iWr = snprintf(acPath, sizeof(acPath), "%s/%s", pcDir, pstEnt->d_name);
    if ((iWr <= 0) || ((size_t)iWr >= sizeof(acPath)))
    {
      continue;
    }
    /* 严格只读非阻塞打开，绝不独占或拦截任何物理键盘设备 */
    iFd = open(acPath, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (iFd < 0)
    {
      if ((EACCES == errno) || (EPERM == errno))
      {
        pstStatus->bPermDenied = 1u;
        pstStatus->u32PermDeniedCount++;
      }
      continue;
    }
    if (0 == yw_evdev__fd_is_keyboard(iFd))
    {
      (void)close(iFd);
      continue;
    }
    if (pstStatus->u32OpenDevs >= YW_LNX_EVDEV_MAX_DEVS)
    {
      (void)close(iFd);
      continue;
    }
    if (NULL != pstEv)
    {
      pstEv->astDevs[pstStatus->u32OpenDevs].iFd = iFd;
    }
    else
    {
      (void)close(iFd);
    }
    pstStatus->u32OpenDevs++;
  }
  (void)closedir(pstDir);

  if (pstStatus->u32OpenDevs > 0u)
  {
    pstStatus->bAvailable = 1u;
  }
  yw_evdev__format_guidance(pstStatus);
}

void yw_linux_evdev_probe_dir(dm_in const char *pcInputDir,
                              dm_out yw_linux_evdev_status_st *pstStatus)
{
  if (NULL != pstStatus)
  {
    yw_evdev__scan_dir(pcInputDir, NULL, pstStatus);
  }
}

static gboolean yw_evdev__on_fd_ready(dm_in gint iFd, dm_in GIOCondition eCond, dm_io gpointer pvData)
{
  yw_linux_evdev_t *pstEv = (yw_linux_evdev_t *)pvData;
  struct input_event astBuf[16];
  size_t uI = 0u;

  if (NULL == pstEv)
  {
    return G_SOURCE_REMOVE;
  }
  if (0 != (eCond & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)))
  {
    for (uI = 0u; uI < YW_LNX_EVDEV_MAX_DEVS; uI++)
    {
      if (pstEv->astDevs[uI].iFd == iFd)
      {
        (void)close(pstEv->astDevs[uI].iFd);
        pstEv->astDevs[uI].iFd = -1;
        pstEv->astDevs[uI].uWatchId = 0u;
        if (pstEv->stStatus.u32OpenDevs > 0u)
        {
          pstEv->stStatus.u32OpenDevs--;
        }
        pstEv->stStatus.bAvailable = (pstEv->stStatus.u32OpenDevs > 0u) ? 1u : 0u;
        yw_evdev__format_guidance(&pstEv->stStatus);
        break;
      }
    }
    return G_SOURCE_REMOVE;
  }

  for (;;)
  {
    ssize_t nRd = read(iFd, astBuf, sizeof(astBuf));
    size_t uCnt = 0u;
    if (nRd <= 0)
    {
      if ((nRd < 0) && (EINTR == errno))
      {
        continue;
      }
      break;
    }
    uCnt = (size_t)nRd / sizeof(struct input_event);
    for (uI = 0u; uI < uCnt; uI++)
    {
      if (EV_KEY == astBuf[uI].type)
      {
        yw_shell_hk_act_et eAct = yw_linux_evdev_feed_key(
            pstEv, astBuf[uI].code, astBuf[uI].value, yw_linux_mono_ms());
        if ((YW_SHELL_HK_ACT_NONE != eAct) && (NULL != pstEv->pfOnAction))
        {
          pstEv->pfOnAction(pstEv->pvUser, eAct);
        }
      }
    }
  }
  return G_SOURCE_CONTINUE;
}

yw_linux_evdev_t *yw_linux_evdev_create_ex(dm_in const char *pcInputDir,
                                           dm_in const yw_shell_hotkey_st *pstHk,
                                           dm_in yw_linux_evdev_action_cb pfOnAction,
                                           dm_io void *pvUser, dm_in uint8_t bAttachLoop)
{
  yw_linux_evdev_t *pstEv = NULL;
  size_t uI = 0u;

  pstEv = (yw_linux_evdev_t *)calloc(1u, sizeof(*pstEv));
  if (NULL == pstEv)
  {
    return NULL;
  }
  for (uI = 0u; uI < YW_LNX_EVDEV_MAX_DEVS; uI++)
  {
    pstEv->astDevs[uI].iFd = -1;
  }
  yw_shell_hk_fsm_init(&pstEv->stFsm, pstHk);
  pstEv->pfOnAction = pfOnAction;
  pstEv->pvUser = pvUser;
  pstEv->bAttachLoop = (0u != bAttachLoop) ? 1u : 0u;

  yw_evdev__scan_dir(pcInputDir, pstEv, &pstEv->stStatus);
  if (0u != pstEv->bAttachLoop)
  {
    for (uI = 0u; uI < pstEv->stStatus.u32OpenDevs; uI++)
    {
      if (pstEv->astDevs[uI].iFd >= 0)
      {
        pstEv->astDevs[uI].uWatchId = g_unix_fd_add(
            pstEv->astDevs[uI].iFd, (GIOCondition)(G_IO_IN | G_IO_HUP | G_IO_ERR),
            yw_evdev__on_fd_ready, pstEv);
      }
    }
  }
  return pstEv;
}

yw_linux_evdev_t *yw_linux_evdev_create(dm_in const yw_shell_hotkey_st *pstHk,
                                        dm_in yw_linux_evdev_action_cb pfOnAction,
                                        dm_io void *pvUser)
{
  return yw_linux_evdev_create_ex(NULL, pstHk, pfOnAction, pvUser, 1u);
}

void yw_linux_evdev_destroy(dm_io yw_linux_evdev_t *pstEv)
{
  size_t uI = 0u;

  if (NULL == pstEv)
  {
    return;
  }
  yw_evdev__cancel_hold_timer(pstEv);
  for (uI = 0u; uI < YW_LNX_EVDEV_MAX_DEVS; uI++)
  {
    if (0u != pstEv->astDevs[uI].uWatchId)
    {
      (void)g_source_remove(pstEv->astDevs[uI].uWatchId);
      pstEv->astDevs[uI].uWatchId = 0u;
    }
    if (pstEv->astDevs[uI].iFd >= 0)
    {
      (void)close(pstEv->astDevs[uI].iFd);
      pstEv->astDevs[uI].iFd = -1;
    }
  }
  free(pstEv);
}

void yw_linux_evdev_get_status(dm_in const yw_linux_evdev_t *pstEv,
                               dm_out yw_linux_evdev_status_st *pstOut)
{
  if ((NULL == pstEv) || (NULL == pstOut))
  {
    return;
  }
  *pstOut = pstEv->stStatus;
}

void yw_linux_evdev_set_config(dm_io yw_linux_evdev_t *pstEv, dm_in int bVoiceEnabled,
                               dm_in const yw_shell_hotkey_st *pstHk, dm_in int bRecordingHk)
{
  if (NULL == pstEv)
  {
    return;
  }
  yw_shell_hk_fsm_set_config(&pstEv->stFsm, bVoiceEnabled, pstHk, bRecordingHk);
  yw_evdev__sync_hold_timer(pstEv);
}

void yw_linux_evdev_set_key_interrupt(dm_io yw_linux_evdev_t *pstEv, dm_in int bEnable)
{
  if (NULL != pstEv)
  {
    yw_shell_hk_fsm_set_key_interrupt(&pstEv->stFsm, bEnable);
  }
}

int yw_linux_evdev_on_voice_state(dm_io yw_linux_evdev_t *pstEv, dm_in uint8_t u8VoiceState,
                                  dm_in uint64_t u64CurUtterId, dm_in uint64_t u64EvUtterId)
{
  int iRc = 0;

  if (NULL == pstEv)
  {
    return 0;
  }
  iRc = yw_shell_hk_fsm_on_voice_state(&pstEv->stFsm, u8VoiceState, u64CurUtterId, u64EvUtterId);
  yw_evdev__sync_hold_timer(pstEv);
  return iRc;
}

void yw_linux_evdev_set_stopping(dm_io yw_linux_evdev_t *pstEv, dm_in int bStopping)
{
  if (NULL != pstEv)
  {
    yw_shell_hk_fsm_set_stopping(&pstEv->stFsm, bStopping);
    yw_evdev__sync_hold_timer(pstEv);
  }
}

yw_shell_hk_act_et yw_linux_evdev_feed_key(dm_io yw_linux_evdev_t *pstEv, dm_in uint16_t u16LinuxCode,
                                           dm_in int32_t i32Value, dm_in uint64_t u64NowMs)
{
  uint16_t u16Key = 0u;
  uint32_t u32SelfMod = 0u;
  uint32_t u32OtherMods = 0u;
  int bIsUp = (0 == i32Value) ? 1 : 0;
  int bIsRepeat = (2 == i32Value) ? 1 : 0;
  int bConsume = 0;
  yw_shell_hk_act_et eAct = YW_SHELL_HK_ACT_NONE;

  if ((NULL == pstEv) || (i32Value < 0) || (i32Value > 2))
  {
    return YW_SHELL_HK_ACT_NONE;
  }
  u16Key = yw_linux_evdev_map_keycode(u16LinuxCode);
  u32SelfMod = yw_evdev__mod_bit_for_shell_key(u16Key);
  u32OtherMods = pstEv->u32HeldMods & (~u32SelfMod);

  if (0u != u32SelfMod)
  {
    if (0 != bIsUp)
    {
      pstEv->u32HeldMods &= (~u32SelfMod);
    }
    else
    {
      pstEv->u32HeldMods |= u32SelfMod;
    }
  }

  eAct = yw_shell_hk_fsm_feed(&pstEv->stFsm, u16Key, bIsUp, 0, bIsRepeat,
                              (0u != u32OtherMods) ? 1 : 0, yw_evdev__is_interrupt_key(u16Key),
                              u32OtherMods, u64NowMs, &bConsume);
  yw_evdev__sync_hold_timer(pstEv);
  return eAct;
}

yw_shell_hk_act_et yw_linux_evdev_poll_hold(dm_io yw_linux_evdev_t *pstEv, dm_in uint64_t u64NowMs)
{
  yw_shell_hk_act_et eAct = YW_SHELL_HK_ACT_NONE;

  if (NULL == pstEv)
  {
    return YW_SHELL_HK_ACT_NONE;
  }
  eAct = yw_shell_hk_fsm_poll_hold(&pstEv->stFsm, u64NowMs);
  yw_evdev__sync_hold_timer(pstEv);
  return eAct;
}

uint32_t yw_linux_evdev_active_timer_count(dm_in const yw_linux_evdev_t *pstEv)
{
  if (NULL == pstEv)
  {
    return 0u;
  }
  return (0u != pstEv->uHoldTimerId) ? 1u : 0u;
}
