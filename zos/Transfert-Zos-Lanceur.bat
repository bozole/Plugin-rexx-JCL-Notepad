@echo off
rem Lanceur du script bidirectionnel de transfert z/OS (double-clic).
rem Le script PowerShell est cherche a cote de ce fichier .bat.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Transfert-Zos-Lanceur.ps1"
