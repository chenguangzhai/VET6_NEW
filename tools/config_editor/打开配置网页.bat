@echo off
chcp 65001 >nul
rem 启动 VET6 配置网页的本地小服务（只监听 127.0.0.1，随机空闲端口），并自动打开浏览器。
rem 服务按脚本位置相对定位 ..\..\User\CompetitionConfig.h —— 不用选文件夹。
title VET6 配置网页 - 本地服务
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0server.ps1" %*
if errorlevel 1 pause
