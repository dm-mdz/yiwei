/**
 ******************************************************************************
 * @file    yw_ibus_main.c
 * @brief   ibus-engine-yiwei 进程入口（支持 --ibus、信号优雅退出与单线程 GMainLoop）。
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************
 */

#include "yw_ibus_engine.h"

#include <glib-unix.h>
#include <ibus.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#define YW_IBUS_COMPONENT_NAME "org.yiwei.IBus.Yiwei"
#define YW_IBUS_ENGINE_NAME "yiwei"
#ifndef YW_VERSION_STR
#define YW_VERSION_STR "0.2.0"
#endif

static void yw_ibus__on_bus_disconnected(dm_io IBusBus *pstBus, dm_io gpointer pvUser)
{
  (void)pstBus;
  (void)pvUser;
  ibus_quit();
}

static gboolean yw_ibus__on_unix_signal(dm_io gpointer pvUser)
{
  guint *puId = (guint *)pvUser;
  if (NULL != puId)
  {
    *puId = 0u;
  }
  ibus_quit();
  return G_SOURCE_REMOVE;
}

static void yw_ibus__print_usage(dm_in const char *pcArgv0)
{
  fprintf(stdout, "Usage: %s [--ibus] [--help]\n", (NULL != pcArgv0) ? pcArgv0 : "ibus-engine-yiwei");
}

int main(int argc, char **argv)
{
  int bLaunchedByIbus = 0;
  int iArg = 0;
  IBusBus *pstBus = NULL;
  IBusFactory *pstFactory = NULL;
  IBusComponent *pstComp = NULL;
  guint uSigTermId = 0u;
  guint uSigIntId = 0u;
  int iRet = 0;

  for (iArg = 1; iArg < argc; iArg++)
  {
    if (0 == strcmp(argv[iArg], "--ibus"))
    {
      bLaunchedByIbus = 1;
    }
    else if ((0 == strcmp(argv[iArg], "--help")) || (0 == strcmp(argv[iArg], "-h")))
    {
      yw_ibus__print_usage(argv[0]);
      return 0;
    }
  }

  ibus_init();
  pstBus = ibus_bus_new();
  if ((NULL == pstBus) || (!ibus_bus_is_connected(pstBus)))
  {
    fprintf(stderr, "ibus-engine-yiwei: failed to connect to ibus-daemon\n");
    if (NULL != pstBus)
    {
      g_object_unref(pstBus);
    }
    return 1;
  }

  (void)g_signal_connect(pstBus, "disconnected", G_CALLBACK(yw_ibus__on_bus_disconnected), NULL);
  uSigTermId = g_unix_signal_add(SIGTERM, yw_ibus__on_unix_signal, &uSigTermId);
  uSigIntId = g_unix_signal_add(SIGINT, yw_ibus__on_unix_signal, &uSigIntId);

  if (0 != yw_ibus_ipc_global_init(NULL))
  {
    fprintf(stderr, "ibus-engine-yiwei: failed to initialize IPC client\n");
    iRet = 1;
  }
  else
  {
    pstFactory = ibus_factory_new(ibus_bus_get_connection(pstBus));
    if (NULL == pstFactory)
    {
      fprintf(stderr, "ibus-engine-yiwei: failed to create IBusFactory\n");
      iRet = 1;
    }
    else
    {
      ibus_factory_add_engine(pstFactory, YW_IBUS_ENGINE_NAME, YW_TYPE_IBUS_ENGINE);
      if (0 != bLaunchedByIbus)
      {
        (void)ibus_bus_request_name(pstBus, YW_IBUS_COMPONENT_NAME, 0u);
      }
      else
      {
        pstComp = ibus_component_new(YW_IBUS_COMPONENT_NAME, "Yiwei Chinese IME", YW_VERSION_STR,
                                     "Apache-2.0", "Yiwei", "", "", "yiwei");
        if (NULL != pstComp)
        {
          ibus_component_add_engine(
              pstComp, ibus_engine_desc_new(YW_IBUS_ENGINE_NAME, "一苇输入法",
                                            "一苇输入法（拼音与语音）", "zh", "Apache-2.0", "Yiwei",
                                            "yiwei", "default"));
          (void)ibus_bus_register_component(pstBus, pstComp);
          g_object_unref(pstComp);
          pstComp = NULL;
        }
      }
      ibus_main();
      g_object_unref(pstFactory);
      pstFactory = NULL;
    }
    yw_ibus_ipc_global_fini();
  }

  if (0u != uSigTermId)
  {
    (void)g_source_remove(uSigTermId);
  }
  if (0u != uSigIntId)
  {
    (void)g_source_remove(uSigIntId);
  }
  g_object_unref(pstBus);
  return iRet;
}
