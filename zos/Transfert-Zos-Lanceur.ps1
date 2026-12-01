# Transfert-Zos-Lanceur.ps1 - lanceur du script bidirectionnel.
#
# Propose le choix du sens de transfert puis enchaine avec
# Transfert-Zos-Bidirectionnel.ps1 (cherche a cote de ce lanceur).
# Peut etre lance depuis une console PowerShell :
#   .\Transfert-Zos-Lanceur.ps1
# ou en double-clic via Transfert-Zos-Lanceur.bat.

# Emplacement du script bidirectionnel : a cote de ce lanceur, sinon a cote
# du plugin (cas ou les deux scripts sont recopies ensemble dans %APPDATA%).
$BidirScript = Join-Path $PSScriptRoot "Transfert-Zos-Bidirectionnel.ps1"
if (-not (Test-Path -LiteralPath $BidirScript -PathType Leaf)) {
    $BidirScript = Join-Path $env:APPDATA "JclRexxIspf\Transfert-Zos-Bidirectionnel.ps1"
}
if (-not (Test-Path -LiteralPath $BidirScript -PathType Leaf)) {
    Clear-Host
    Write-Host "[ERREUR] Transfert-Zos-Bidirectionnel.ps1 introuvable." -ForegroundColor Red
    Write-Host "         Placez-le a cote de ce lanceur (ou dans %APPDATA%\JclRexxIspf)." -ForegroundColor Red
    [void](Read-Host "`nAppuyez sur Entree pour fermer cette fenetre")
    exit 1
}

while ($true) {
    Clear-Host
    Write-Host "==============================================================" -ForegroundColor Cyan
    Write-Host "        TRANSFERTS z/OS - Choisissez le sens du transfert" -ForegroundColor Cyan
    Write-Host "==============================================================" -ForegroundColor Cyan
    Write-Host ""
    Write-Host "   1 - ENVOYER des fichiers Windows vers un PDS z/OS" -ForegroundColor White
    Write-Host "   2 - RECUPERER un membre ou un PDS complet de z/OS" -ForegroundColor White
    Write-Host "         (au format UTF-8 sur votre PC)" -ForegroundColor DarkGray
    Write-Host ""
    Write-Host "   Q - Quitter" -ForegroundColor DarkGray
    Write-Host ""

    $Choice = (Read-Host "Votre choix [1/2/Q]").Trim().ToUpper()

    switch ($Choice) {
        "1" {
            & $BidirScript -Direction Envoi
        }
        "E" {
            & $BidirScript -Direction Envoi
        }
        "2" {
            & $BidirScript -Direction Recuperation
        }
        "R" {
            & $BidirScript -Direction Recuperation
        }
        "Q" {
            Write-Host "`nA bientot !" -ForegroundColor Cyan
            exit 0
        }
        default {
            Write-Host "`nChoix invalide : '$Choice' (attendu : 1, 2 ou Q)." -ForegroundColor Yellow
            [void](Read-Host "Appuyez sur Entree pour revenir au menu")
        }
    }
}
