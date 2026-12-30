@echo off
rem Opens the Game Packer on this PC. Nothing to install, and nothing leaves this computer.
title HardRPG Game Packer
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0web\serve.ps1"
if errorlevel 1 pause
