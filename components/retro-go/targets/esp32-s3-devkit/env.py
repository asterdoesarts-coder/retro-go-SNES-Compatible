# This file is injected late into rg_tool.py, you can run arbitrary python code here
# For example override python variables or set environment variables with os.putenv

# Espressif chip in the device
IDF_TARGET = "esp32s3"
# .fw file format, if supported by the device
FW_FORMAT = "none"
# Default apps to build when none is specified (comment to build all)
# DEFAULT_APPS = "launcher prboom-go"
PROJECT_APPS['boot-menu'] = [0, 16, 1048576]
PROJECT_APPS['launcher']  = [0, 16, 1048576]
PROJECT_APPS['ext-app']   = [0, 16, 1572864]
PROJECT_APPS['ext-app2']  = [0, 16, 1572864]
DEFAULT_APPS = "boot-menu retro-core prboom-go gwenesis fmsx launcher ext-app ext-app2"
