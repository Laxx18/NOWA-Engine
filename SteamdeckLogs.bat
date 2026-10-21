@echo off
rem Holt alle Logs von PrehistoricLax vom Steam Deck. Die Arbeit macht deck_logs_holen.ps1 im selben Ordner.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0deck_logs_holen.ps1"
pause
