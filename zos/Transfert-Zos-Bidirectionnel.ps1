# Transfert-Zos-Bidirectionnel.ps1 - script AUTONOME de transfert FTPS avec
# z/OS, dans les deux sens (ne sert pas au plugin, qui utilise Transfert-Zos.ps1).
#
#   ENVOI       : fichiers Windows  -> membres d'un PDS z/OS (UTF-8 -> IBM-1147)
#   RECUPERATION: membres d'un PDS z/OS -> fichiers Windows (IBM-1147 -> UTF-8)
#
# Exemples :
#   .\Transfert-Zos-Bidirectionnel.ps1                          (mode interactif)
#   .\Transfert-Zos-Bidirectionnel.ps1 -Direction Envoi -FilePaths "C:\src\SAMPLE.jcl" -TargetPds MON.PDS.SOURCE -MemberName SAMPLE
#   .\Transfert-Zos-Bidirectionnel.ps1 -Direction Recuperation -SourcePds MON.PDS.SOURCE(SAMPLE)
#   .\Transfert-Zos-Bidirectionnel.ps1 -Direction Recuperation -SourcePds MON.PDS.SOURCE -DestDir "C:\tmp\recup"
#
# Securite (identique au script du plugin) :
#   - TLS 1.2 minimum ; verification du serveur par empreinte de cle publique
#     (--pinnedpubkey via -ZosPin ou variable d'env ZOS_PIN), EN COMPLEMENT de
#     -k car sous Windows curl utilise schannel et --pinnedpubkey NE REMPLACE
#     PAS la verification de la chaine de certificats (sinon erreur 60) ;
#   - mot de passe jamais en ligne de commande (variable d'env ZOS_PASS ou
#     saisie masquee) ; fichier netrc temporaire a permissions restreintes,
#     supprime meme en cas d'erreur (try/finally) ;
#   - validation des noms de PDS et de membres (anti-injection).
#
# ATTENTION : FTPS explicite avec -k (certificat non verifie) - solution
# transitoire faute de certificat disponible sur la machine z/OS. La procedure
# de verification complete (export du certificat racine + certutil) est
# documentee dans l'entete de Transfert-Zos.ps1.

param (
    [Parameter(Mandatory=$false)] [ValidateSet('Envoi','Recuperation')] [string]$Direction = 'Envoi',
    # Sens Windows -> z/OS :
    [Parameter(Mandatory=$false)] [string[]]$FilePaths,
    [Parameter(Mandatory=$false)] [string]$TargetPds,
    [Parameter(Mandatory=$false)] [string]$MemberName,
    # Sens z/OS -> Windows :
    [Parameter(Mandatory=$false)] [string]$SourcePds,
    [Parameter(Mandatory=$false)] [string]$DestDir,
    # Commun :
    [Parameter(Mandatory=$false)] [string]$ZosUser,
    [Parameter(Mandatory=$false)] [string]$ZosHost,
    [Parameter(Mandatory=$false)] [string]$ZosPin
)

# --- TLS : empreinte de cle publique (voir entete) -------------------------

if ([string]::IsNullOrWhiteSpace($ZosPin)) { $ZosPin = $env:ZOS_PIN }

$CurlTls = @('--tlsv1.2', '-k')
if (-not [string]::IsNullOrWhiteSpace($ZosPin)) {
    # Accepter une valeur avec ou sans prefixe sha256// (evite le double
    # prefixe sha256//sha256//... si la variable a ete posee complete).
    $pin = ($ZosPin -replace '^sha256//', '')
    $CurlTls = @('--tlsv1.2', '-k', '--pinnedpubkey', "sha256//$pin")
    Write-Host "[INFO] Empreinte de cle publique du serveur activee (complement de -k)." -ForegroundColor DarkGray
}

# La console reste affichee jusqu'a une touche, meme en cas d'erreur.
function Stop-Transfer([int]$Code) {
    if ($Code -ne 0) {
        Write-Host "`n[FIN] Transfert termine avec erreurs (code $Code)." -ForegroundColor Red
    }
    [void](Read-Host "`nAppuyez sur Entree pour fermer cette fenetre")
    exit $Code
}

# Hote z/OS : parametre, puis variable d'environnement, puis valeur par defaut
# (PENSEZ A REMPLACER PAR VOTRE VRAIE IP / DNS z/OS CI-DESSOUS)
if ([string]::IsNullOrWhiteSpace($ZosHost)) { $ZosHost = $env:ZOS_HOST }
if ([string]::IsNullOrWhiteSpace($ZosHost)) { $ZosHost = "toto.tata.titi" }

# Page de codes EBCDIC cote z/OS ("IBM-1147" pour Francais + Euro, "IBM-297"
# pour Francais standard) et ISO-8859-15 cote Windows.
$ZosCodePage = "IBM-1147"
$Iso8859_15 = [System.Text.Encoding]::GetEncoding(28605)

# Validation d'un nom de PDS : qualifiers de 1 a 8 caracteres A-Z 0-9 # $ @,
# separes par des points (anti-injection, le nom est enchasse dans des
# commandes FTP et des URL).
function Test-PdsName([string]$Name) {
    return ($Name -match '^[A-Z0-9#$@]{1,8}(\.[A-Z0-9#$@]{1,8}){1,4}$')
}

Write-Host "======================================================================" -ForegroundColor Cyan
if ($Direction -eq 'Envoi') {
    Write-Host "       TRANSFERT BIDIRECTIONNEL z/OS - ENVOI (Windows -> PDS)" -ForegroundColor Cyan
} else {
    Write-Host "    TRANSFERT BIDIRECTIONNEL z/OS - RECUPERATION (PDS -> Windows)" -ForegroundColor Cyan
}
Write-Host "======================================================================" -ForegroundColor Cyan

if ([string]::IsNullOrWhiteSpace($ZosPin)) {
    Write-Host "[ATTENTION] Certificat serveur NON verifie (-k)." -ForegroundColor Yellow
    Write-Host "            Definissez ZOS_PIN (empreinte SHA256 de la cle publique du" -ForegroundColor Yellow
    Write-Host "            serveur, voir entete du script) pour activer la verification." -ForegroundColor Yellow
}

# --- 1. IDENTIFIANTS --------------------------------------------------------

while ([string]::IsNullOrWhiteSpace($ZosUser)) {
    $ZosUser = (Read-Host "1. User z/OS").Trim().ToUpper()
}

if (-not [string]::IsNullOrWhiteSpace($env:ZOS_PASS)) {
    $ZosPass = $env:ZOS_PASS
    Remove-Item Env:\ZOS_PASS -ErrorAction SilentlyContinue
    Write-Host "[INFO] Mot de passe recu de la variable d'environnement (non affiche)." -ForegroundColor DarkGray
} else {
    $SecurePass = Read-Host "2. Mot de passe z/OS pour $ZosUser" -AsSecureString
    $BSTR = [System.Runtime.InteropServices.Marshal]::SecureStringToBSTR($SecurePass)
    $ZosPass = [System.Runtime.InteropServices.Marshal]::PtrToStringAuto($BSTR)
    [System.Runtime.InteropServices.Marshal]::ZeroFreeBSTR($BSTR)
}

$NetrcFile = Join-Path $env:TEMP "zos_netrc_$(Get-Random).tmp"
@"
machine $ZosHost
login $ZosUser
password $ZosPass
"@ | Set-Content -Path $NetrcFile -Encoding ASCII

# Le fichier netrc contient le mot de passe : permissions restreintes a
# l'utilisateur courant (retire l'heritage standard de %TEMP%).
try { icacls $NetrcFile /inheritance:r /grant:r "${env:USERNAME}:F" | Out-Null } catch { }

# A partir d'ici, tout est protege par try/finally : le fichier netrc (qui
# contient le mot de passe) est supprime meme en cas d'erreur ou de Ctrl+C.
try {

if ($Direction -eq 'Envoi') {

    # ========================================================================
    # SENS Windows -> z/OS
    # ========================================================================

    # --- 2. FICHIERS LOCAUX -------------------------------------------------

    if (-not $FilePaths -or $FilePaths.Count -eq 0) {
        Add-Type -AssemblyName System.Windows.Forms
        $FolderMarker = "Selectionner_dossier_complet"
        $Dialog = New-Object System.Windows.Forms.OpenFileDialog
        $Dialog.Title = "Selectionnez des fichiers OU cliquez sur 'Ouvrir' pour prendre tout le dossier"
        $Dialog.Multiselect = $true
        $Dialog.ValidateNames = $false
        $Dialog.CheckFileExists = $false
        $Dialog.CheckPathExists = $true
        $Dialog.FileName = $FolderMarker
        $Dialog.Filter = "Tous les fichiers (*.*)|*.*"
        $TopForm = New-Object System.Windows.Forms.Form
        $TopForm.TopMost = $true
        $Result = $Dialog.ShowDialog($TopForm)
        $TopForm.Dispose()
        if ($Result -ne [System.Windows.Forms.DialogResult]::OK -or $Dialog.FileNames.Count -eq 0) {
            Write-Host "`n[INFO] Selection annulee par l'utilisateur." -ForegroundColor Yellow
            Stop-Transfer 0
        }
        $ResolvedFiles = @()
        foreach ($Item in $Dialog.FileNames) {
            if ($Item -like "*$FolderMarker*") {
                $TargetFolder = Split-Path -Path $Item -Parent
                $ResolvedFiles += Get-ChildItem -LiteralPath $TargetFolder -File
            } elseif (Test-Path -LiteralPath $Item -PathType Container) {
                $ResolvedFiles += Get-ChildItem -LiteralPath $Item -File
            } elseif (Test-Path -LiteralPath $Item -PathType Leaf) {
                $ResolvedFiles += Get-Item -LiteralPath $Item
            }
        }
        $Files = @($ResolvedFiles | Sort-Object FullName -Unique)
    } else {
        $Files = @($FilePaths | ForEach-Object { Get-Item -LiteralPath $_ } | Sort-Object FullName -Unique)
    }

    if ($Files.Count -eq 0) {
        Write-Host "`n[ATTENTION] Aucun fichier trouve dans la selection." -ForegroundColor Yellow
        Stop-Transfer 0
    }

    Write-Host "`n$($Files.Count) fichier(s) pret(s) pour le transfert :"
    $Files | ForEach-Object { Write-Host "  - $($_.Name)" }

    # --- 3. PDS CIBLE -------------------------------------------------------

    while ([string]::IsNullOrWhiteSpace($TargetPds)) {
        $TargetPds = (Read-Host "3. Bibliotheque cible z/OS (ex: MON.PDS.CIBLE)").Trim().ToUpper()
    }

    if (-not (Test-PdsName $TargetPds)) {
        Write-Host "[ERREUR] Nom de PDS invalide : '$TargetPds'" -ForegroundColor Red
        Write-Host "         Qualifiers de 1 a 8 caracteres (A-Z 0-9 # `$ @), separes par des points."
        Stop-Transfer 1
    }

    # --- 4. VERIFICATION / CREATION DU PDS ----------------------------------

    Write-Host "`nVerification de l'existence de '$TargetPds' sur z/OS..." -ForegroundColor Cyan
    $PdsUrl = "ftp://$ZosHost/'$TargetPds'/"
    $CheckOutput = & curl.exe @CurlTls --ssl-reqd -s -S --list-only --netrc-file "$NetrcFile" "$PdsUrl" 2>&1

    if ($LASTEXITCODE -ne 0) {
        Write-Host "[INFO] Reponse z/OS : $CheckOutput" -ForegroundColor DarkGray
        Write-Host "[INFO] La bibliotheque '$TargetPds' n'existe pas (ou est vide)." -ForegroundColor Yellow
        $CreateChoice = (Read-Host "Voulez-vous tenter de creer '$TargetPds' ? (O/N/I pour Ignorer) [Defaut: O]").Trim().ToUpper()

        if ($CreateChoice -eq "" -or $CreateChoice -eq "O" -or $CreateChoice -eq "Y") {
            $Recfm = (Read-Host "Format d'enregistrement RECFM (FB ou VB) [Defaut: FB]").Trim().ToUpper()
            if ($Recfm -ne "FB" -and $Recfm -ne "VB") { $Recfm = "FB" }
            $Lrecl = (Read-Host "Longueur d'enregistrement LRECL [Defaut: 80]").Trim()
            if ([string]::IsNullOrWhiteSpace($Lrecl)) { $Lrecl = "80" }
            $Primary = (Read-Host "Espace primaire en pistes [Defaut: 15]").Trim()
            if ([string]::IsNullOrWhiteSpace($Primary)) { $Primary = "15" }
            $Secondary = (Read-Host "Espace secondaire en pistes [Defaut: 5]").Trim()
            if ([string]::IsNullOrWhiteSpace($Secondary)) { $Secondary = "5" }
            $SiteAlloc = "SITE DSNTYPE=LIBRARY RECFM=$Recfm LRECL=$Lrecl BLKSIZE=27920 TRACKS PRIMARY=$Primary SECONDARY=$Secondary"

            Write-Host "`nCreation de '$TargetPds' en cours ($SiteAlloc)..." -ForegroundColor Cyan
            $MkOutput = & curl.exe @CurlTls --ssl-reqd -s -S --netrc-file "$NetrcFile" -Q "$SiteAlloc" -Q "MKD '$TargetPds'" "ftp://$ZosHost/" 2>&1
            if ($LASTEXITCODE -ne 0) {
                Write-Host "[ERREUR] Impossible de creer '$TargetPds' : $MkOutput" -ForegroundColor Red
                Stop-Transfer 1
            }
            Write-Host "[OK] Bibliotheque '$TargetPds' creee avec succes." -ForegroundColor Green
        } elseif ($CreateChoice -eq "I") {
            Write-Host "[INFO] Creation ignoree, tentative directe de transfert..." -ForegroundColor Cyan
        } else {
            Write-Host "Transfert annule par l'utilisateur." -ForegroundColor Yellow
            Stop-Transfer 0
        }
    } else {
        Write-Host "[OK] La bibliotheque '$TargetPds' existe deja." -ForegroundColor Green
    }

    # --- 5. TRANSFERTS (conversion UTF-8 -> ISO-8859-15 -> IBM-1147) ---------

    Write-Host "`nDebut des transferts FTPS vers $ZosHost ($TargetPds)..."
    Write-Host "----------------------------------------------------------------------"

    $Iso8859_15_Strict = [System.Text.Encoding]::GetEncoding(
        28605,
        [System.Text.EncoderFallback]::ExceptionFallback,
        [System.Text.DecoderFallback]::ReplacementFallback
    )

    foreach ($File in $Files) {
        if ($MemberName -and $Files.Count -eq 1) {
            $MemberName2 = ($MemberName.Trim().ToUpper())
        } else {
            $MemberName2 = $File.BaseName.ToUpper()
        }
        # Sanitisation : seuls A-Z 0-9 # $ @ sont valides pour un membre z/OS.
        $MemberName2 = ($MemberName2 -replace '[^A-Z0-9#$@]', '')
        if ($MemberName2.Length -gt 8) { $MemberName2 = $MemberName2.Substring(0, 8) }
        if (-not $MemberName2) { $MemberName2 = "MEMBRE" }

        Write-Host "Analyse et envoi de [$($File.Name)] vers membre [$MemberName2]..."

        $Lines = [System.IO.File]::ReadAllLines($File.FullName, [System.Text.Encoding]::UTF8)

        for ($i = 0; $i -lt $Lines.Count; $i++) {
            $LineNum = $i + 1
            $LineText = $Lines[$i]
            if ($LineText.Length -gt 80) {
                Write-Host "  [ALERTE LRECL] Ligne $LineNum fait $($LineText.Length) caracteres (> 80) : risque de troncature sur z/OS !" -ForegroundColor Yellow
            }
            try {
                $null = $Iso8859_15_Strict.GetBytes($LineText)
            } catch {
                Write-Host "  [ALERTE ENCODAGE] Ligne $LineNum contient des caracteres hors ISO-8859-15 -> seront remplaces par '?'" -ForegroundColor Yellow
            }
        }

        $TmpFile = Join-Path $env:TEMP "zos_conv_$(Get-Random).tmp"
        $Content = ($Lines -join "`r`n") + "`r`n"
        [System.IO.File]::WriteAllText($TmpFile, $Content, $Iso8859_15)

        $Url = "ftp://$ZosHost/'$TargetPds($MemberName2)'"
        & curl.exe @CurlTls --ssl-reqd --use-ascii -s -S --netrc-file "$NetrcFile" `
            -Q "SITE ENCODING=SBCS" `
            -Q "SITE SBDATACONN=($ZosCodePage,ISO8859-15)" `
            -T "$TmpFile" "$Url"

        if ($LASTEXITCODE -ne 0) {
            Write-Host "[ERREUR] Echec du transfert pour $($File.Name) (Code: $LASTEXITCODE)" -ForegroundColor Red
        } else {
            Write-Host "[OK] $MemberName2 transfere.`n" -ForegroundColor Green
        }

        Remove-Item -LiteralPath $TmpFile -Force -ErrorAction SilentlyContinue
    }

} else {

    # ========================================================================
    # SENS z/OS -> Windows
    # ========================================================================

    # --- 2. SOURCE z/OS (PDS ou PDS(MEMBRE)) --------------------------------

    while ([string]::IsNullOrWhiteSpace($SourcePds)) {
        $SourcePds = (Read-Host "3. Source z/OS : PDS ou PDS(MEMBRE) (ex: MON.PDS.SOURCE ou MON.PDS.SOURCE(SAMPLE))").Trim().ToUpper()
    }

    $ListPds = $SourcePds
    $AskMember = ""
    if ($SourcePds -match '^([^\(]+)\(([^\)]+)\)$') {
        $ListPds = $Matches[1].Trim()
        $AskMember = ($Matches[2].Trim() -replace '[^A-Z0-9#$@]', '')
        if ($AskMember.Length -gt 8) { $AskMember = $AskMember.Substring(0, 8) }
        if (-not $AskMember) {
            Write-Host "[ERREUR] Nom de membre invalide dans '$SourcePds'." -ForegroundColor Red
            Stop-Transfer 1
        }
    }

    if (-not (Test-PdsName $ListPds)) {
        Write-Host "[ERREUR] Nom de PDS invalide : '$ListPds'" -ForegroundColor Red
        Write-Host "         Qualifiers de 1 a 8 caracteres (A-Z 0-9 # `$ @), separes par des points."
        Stop-Transfer 1
    }

    # --- 3. DOSSIER DE DESTINATION ------------------------------------------

    if ([string]::IsNullOrWhiteSpace($DestDir)) {
        $DestDir = Join-Path ([Environment]::GetFolderPath('MyDocuments')) "zOS-Recuperation"
    }
    if (-not (Test-Path -LiteralPath $DestDir -PathType Container)) {
        New-Item -ItemType Directory -Path $DestDir -Force | Out-Null
        Write-Host "[INFO] Dossier de destination cree : $DestDir" -ForegroundColor DarkGray
    } else {
        Write-Host "[INFO] Dossier de destination : $DestDir" -ForegroundColor DarkGray
    }

    # --- 4. LISTE DES MEMBRES A RECUPERER -----------------------------------

    if ($AskMember) {
        $Members = @($AskMember)
        Write-Host "`nRecuperation du membre [$AskMember] du PDS '$ListPds'..." -ForegroundColor Cyan
    } else {
        Write-Host "`nInterrogation de '$ListPds' sur z/OS..." -ForegroundColor Cyan
        $PdsUrl = "ftp://$ZosHost/'$ListPds'/"
        $ListOutput = & curl.exe @CurlTls --ssl-reqd -s -S --list-only --netrc-file "$NetrcFile" "$PdsUrl" 2>&1
        if ($LASTEXITCODE -ne 0) {
            Write-Host "[ERREUR] Impossible de lister '$ListPds' : $ListOutput" -ForegroundColor Red
            Stop-Transfer 1
        }
        # Sortie LIST z/OS : nom du membre en 1ere colonne de chaque ligne
        # (suivi de VV.MM, dates, etc.). On ne garde que les noms valides.
        $Members = @()
        foreach ($Line in ($ListOutput -split "\r?\n")) {
            $First = ($Line.Trim() -split '\s+')[0]
            if ($First -and $First -ne 'NAME' -and $First -match '^[A-Z0-9#$@]{1,8}$') {
                $Members += $First
            }
        }
        $Members = @($Members | Sort-Object -Unique)
        if ($Members.Count -eq 0) {
            Write-Host "[ATTENTION] Le PDS '$ListPds' semble vide (ou inaccessible)." -ForegroundColor Yellow
            Write-Host "Reponse z/OS : $ListOutput" -ForegroundColor DarkGray
            Stop-Transfer 0
        }
        Write-Host "[OK] $($Members.Count) membre(s) trouve(s) : $($Members -join ', ')" -ForegroundColor Green
        $Pick = (Read-Host "Membre(s) a recuperer : numero, nom, 'TOUS' (ou *) [Defaut: TOUS]").Trim().ToUpper()

        if ($Pick -eq "" -or $Pick -eq "TOUS" -or $Pick -eq "*") {
            # tous les membres
        } elseif ($Pick -match '^\d+$') {
            $Idx = [int]$Pick
            if ($Idx -lt 1 -or $Idx -gt $Members.Count) {
                Write-Host "[ERREUR] Numero hors liste (1 a $($Members.Count))." -ForegroundColor Red
                Stop-Transfer 1
            }
            $Members = @($Members[$Idx - 1])
        } else {
            $One = ($Pick -replace '[^A-Z0-9#$@]', '')
            if (-not $One -or $Members -notcontains $One) {
                Write-Host "[ERREUR] Membre '$One' absent de la liste." -ForegroundColor Red
                Stop-Transfer 1
            }
            $Members = @($One)
        }
    }

    # --- 5. TRANSFERTS (IBM-1147 -> ISO-8859-15 -> UTF-8) -------------------

    Write-Host "`nDebut des recuperations FTPS depuis $ZosHost ($ListPds)..."
    Write-Host "----------------------------------------------------------------------"

    $Utf8WithBom = New-Object System.Text.UTF8Encoding($true)

    foreach ($Mem in $Members) {
        Write-Host "Recuperation du membre [$Mem]..."

        $TmpFile = Join-Path $env:TEMP "zos_recup_$(Get-Random).tmp"
        $Url = "ftp://$ZosHost/'$ListPds($Mem)'"

        # --use-ascii : TYPE A cote FTP -> z/OS envoie le texte du membre
        # (EBCDIC) converti vers ISO8859-15 (SBDATACONN) avec des fins de
        # ligne CRLF ; le fichier temporaire est donc en ISO-8859-15.
        & curl.exe @CurlTls --ssl-reqd --use-ascii -s -S --netrc-file "$NetrcFile" `
            -Q "SITE ENCODING=SBCS" `
            -Q "SITE SBDATACONN=($ZosCodePage,ISO8859-15)" `
            -o "$TmpFile" "$Url"

        if ($LASTEXITCODE -ne 0) {
            Write-Host "[ERREUR] Echec de la recuperation du membre $Mem (Code: $LASTEXITCODE)" -ForegroundColor Red
            Remove-Item -LiteralPath $TmpFile -Force -ErrorAction SilentlyContinue
            continue
        }

        if ((Get-Item -LiteralPath $TmpFile -ErrorAction SilentlyContinue).Length -eq 0) {
            Write-Host "[ATTENTION] Membre $Mem vide sur z/OS (ou inexistant)." -ForegroundColor Yellow
            Remove-Item -LiteralPath $TmpFile -Force -ErrorAction SilentlyContinue
            continue
        }

        # Conversion ISO-8859-15 -> UTF-8 (avec BOM, pour un affichage
        # correct par defaut dans le Bloc-notes / Notepad++ sous Windows).
        $Text = [System.IO.File]::ReadAllText($TmpFile, $Iso8859_15)
        $Text = $Text -replace "`r`n", "`n"
        $Text = $Text.TrimEnd("`n")

        # Extension heuristique : EXEC/REXX -> .rexx, JCL/PROC/CNTL -> .jcl,
        # sinon .txt (nom de fichier : membre + extension).
        $Ext = ".txt"
        if ($ListPds -match 'REXX|EXEC')  { $Ext = ".rexx" }
        if ($ListPds -match 'JCL|PROC|CNTL') { $Ext = ".jcl" }

        $OutFile = Join-Path $DestDir ("$Mem$Ext")
        [System.IO.File]::WriteAllText($OutFile, $Text + "`r`n", $Utf8WithBom)
        Write-Host "[OK] $Mem recupere -> $OutFile (UTF-8)" -ForegroundColor Green

        Remove-Item -LiteralPath $TmpFile -Force -ErrorAction SilentlyContinue
    }

}

} finally {
    Remove-Item -LiteralPath $NetrcFile -Force -ErrorAction SilentlyContinue
}

Write-Host "----------------------------------------------------------------------"
Write-Host "Traitement termine." -ForegroundColor Cyan
[void](Read-Host "`nAppuyez sur Entree pour fermer cette fenetre")
