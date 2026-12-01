# Transfert-Zos.ps1 - envoi de fichiers Windows vers un PDS z/OS (FTPS curl.exe).
#
# Socle : script original de l'utilisateur (valide sur sa machine z/OS).
# Adaptations pour le plugin Notepad++ JclRexxIspf :
#   - parametres -ZosHost / -MemberName ajoutes ;
#   - mot de passe lu dans la variable d'environnement ZOS_PASS (posee puis
#     supprimee par le plugin) - jamais en ligne de commande ;
#   - variable ZOS_HOST possible en alternative au parametre.
# Utilisable aussi hors du plugin :
#   .\Transfert-Zos.ps1 -FilePaths "C:\src\SAMPLE.jcl" [-ZosHost h] [-ZosUser u] [-TargetPds PDS]
#
# ATTENTION : FTPS explicite avec -k (certificat non verifie) - solution
# transitoire faute de certificat disponible sur la machine z/OS.

param (
    [Parameter(Mandatory=$false)] [string[]]$FilePaths,
    [Parameter(Mandatory=$false)] [string]$ZosUser,
    [Parameter(Mandatory=$false)] [string]$TargetPds,
    [Parameter(Mandatory=$false)] [string]$ZosHost,
    [Parameter(Mandatory=$false)] [string]$MemberName,
    [Parameter(Mandatory=$false)] [string]$ZosPin
)

# Empreinte de cle publique TLS (SHA256 base64) du serveur z/OS.
# Si renseignee (-ZosPin ou variable d'env ZOS_PIN), curl identifie le serveur
# par cette empreinte, EN COMPLEMENT de -k : sous Windows, curl utilise le
# moteur schannel et --pinnedpubkey NE REMPLACE PAS la verification de la
# chaine de certificats contre le magasin Windows (sinon erreur 60
# SEC_E_UNTRUSTED_ROOT). On garde donc -k et on ajoute l'empreinte.
#
# Verification COMPLETE (sans -k) possible sans toucher a la machine z/OS :
# le serveur envoie sa chaine lors du TLS ; on peut exporter le certificat
# racine depuis la poignee de main (machine linux de confiance) :
#   openssl s_client -connect HOTE:21 -starttls ftp -showcerts </dev/null \
#     2>/dev/null | tee chaine.txt   (dernier bloc CERTIFICATE = racine)
# puis l'installer pour l'utilisateur Windows (sans droits admin) :
#   certutil -user -addstore Root racine.cer
# Dans ce cas, avec IT au courant (cela fait confiance a cette CA interne
# pour la session Windows de l'utilisateur).
#
# Calcul de l'empreinte une fois pour toutes (machine linux) :
#   openssl s_client -connect HOTE:21 -starttls ftp </dev/null 2>/dev/null \
#     | openssl x509 -pubkey -noout \
#     | openssl pkey -pubin -outform DER \
#     | openssl sha256 -binary | base64
if ([string]::IsNullOrWhiteSpace($ZosPin)) { $ZosPin = $env:ZOS_PIN }

# Options TLS communes a tous les appels curl :
#   - TLS 1.2 minimum ;
#   - verification par empreinte (--pinnedpubkey) si ZOS_PIN est fournie,
#     sinon -k (certificat non verifie, solution transitoire).
$CurlTls = @('--tlsv1.2', '-k')
if (-not [string]::IsNullOrWhiteSpace($ZosPin)) {
    # Accepter une valeur avec ou sans prefixe sha256// : si la variable a ete
    # posee complete (cas d'un setx ZOS_PIN sha256//XXX...), retirer le prefixe
    # existant avant de le reconstruire, sinon curl recoit sha256//sha256//XXX
    # et rejette l'empreinte (erreur 90) alors que l'empreinte est correcte.
    $pin = ($ZosPin -replace '^sha256//', '')
    $CurlTls = @('--tlsv1.2', '-k', '--pinnedpubkey', "sha256//$pin")
    Write-Host "[INFO] Empreinte de cle publique du serveur activee (complement de -k)." -ForegroundColor DarkGray
}

# Toutes les sorties du script passent par ici : la console (ouverte par le
# plugin avec une duree de vie propre) reste affichee jusqu'a une touche,
# sinon elle se referme trop vite pour lire le resultat.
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

Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host "               TRANSFERT FTPS WINDOWS -> PDS z/OS" -ForegroundColor Cyan
Write-Host "======================================================================`n" -ForegroundColor Cyan

if ([string]::IsNullOrWhiteSpace($ZosPin)) {
    Write-Host "[ATTENTION] Certificat serveur NON verifie (-k)." -ForegroundColor Yellow
    Write-Host "            Definissez la variable d'environnement ZOS_PIN (empreinte SHA256" -ForegroundColor Yellow
    Write-Host "            de la cle publique du serveur, voir entete du script) pour activer" -ForegroundColor Yellow
    Write-Host "            la verification. NB : redemarrer Notepad++ apres un setx." -ForegroundColor Yellow
}

# --- 1. FICHIERS (parametres du plugin, sinon selection graphique) ---------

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

Write-Host "`n$($Files.Count) fichier(s) pret(s) pour le transfert :" -ForegroundColor Green
$Files | ForEach-Object { Write-Host "  - $($_.Name)" }
Write-Host ""

# --- 2. IDENTIFIANTS -------------------------------------------------------

while ([string]::IsNullOrWhiteSpace($ZosUser)) {
    $ZosUser = (Read-Host "2. User z/OS").Trim().ToUpper()
}
while ([string]::IsNullOrWhiteSpace($TargetPds)) {
    $TargetPds = (Read-Host "3. Bibliotheque cible z/OS (ex: MON.PDS.CIBLE)").Trim().ToUpper()
}

# Validation anti-injection : le nom de PDS est enchasse dans des commandes
# FTP (-Q "MKD '...'", URL). On n'accepte que des noms z/OS valides :
# qualifiers de 1 a 8 caracteres A-Z 0-9 # $ @, separes par des points.
if ($TargetPds -notmatch '^[A-Z0-9#$@]{1,8}(\.[A-Z0-9#$@]{1,8}){1,4}$') {
    Write-Host "[ERREUR] Nom de PDS invalide : '$TargetPds'" -ForegroundColor Red
    Write-Host "         Qualifiers de 1 a 8 caracteres (A-Z 0-9 # $ @), separes par des points."
    Stop-Transfer 1
}

# Mot de passe : variable d'environnement (posee par le plugin), sinon saisie.
if (-not [string]::IsNullOrWhiteSpace($env:ZOS_PASS)) {
    $ZosPass = $env:ZOS_PASS
    Remove-Item Env:\ZOS_PASS -ErrorAction SilentlyContinue
    Write-Host "[INFO] Mot de passe recu du plugin (non affiche)." -ForegroundColor DarkGray
} else {
    $SecurePass = Read-Host "4. Mot de passe z/OS pour $ZosUser" -AsSecureString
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

# Le fichier netrc contient le mot de passe : on restreint les permissions au
# seul utilisateur courant (retire l'heritage standard de %TEMP%).
try { icacls $NetrcFile /inheritance:r /grant:r "${env:USERNAME}:F" | Out-Null } catch { }

# --- A partir d'ici, tout est protege par try/finally : le fichier netrc
# (qui contient le mot de passe) est supprime meme en cas d'erreur ou de
# Ctrl+C pendant le traitement. ---
try {

# --- 3. VERIFICATION / CREATION DU PDS -------------------------------------

Write-Host "`nVerification de l'existence de '$TargetPds' sur z/OS..." -ForegroundColor Cyan

$PdsUrl = "ftp://$ZosHost/'$TargetPds'/"
$CheckOutput = & curl.exe @CurlTls --ssl-reqd -s -S --list-only --netrc-file "$NetrcFile" "$PdsUrl" 2>&1

if ($LASTEXITCODE -ne 0) {
    Write-Host "[INFO] Reponse z/OS : $CheckOutput" -ForegroundColor DarkGray
    Write-Host "[INFO] La bibliotheque '$TargetPds' n'existe pas (ou est vide)." -ForegroundColor Yellow
    $CreateChoice = (Read-Host "Voulez-vous tenter de creer '$TargetPds' sur z/OS ? (O/N/I pour Ignorer et transferer quand meme) [Defaut: O]").Trim().ToUpper()

    if ($CreateChoice -eq "" -or $CreateChoice -eq "O" -or $CreateChoice -eq "Y") {
        Write-Host "`n--- Parametres d'allocation (Appuyez sur Entree pour les valeurs par defaut) ---" -ForegroundColor Cyan

        $DsType = (Read-Host "Type de bibliotheque (PDS ou PDSE) [Defaut: PDSE]").Trim().ToUpper()
        if ($DsType -ne "PDS" -and $DsType -ne "PDSE") { $DsType = "PDSE" }

        $Recfm = (Read-Host "Format d'enregistrement RECFM (FB ou VB) [Defaut: FB]").Trim().ToUpper()
        if ($Recfm -ne "FB" -and $Recfm -ne "VB") { $Recfm = "FB" }

        $Lrecl = (Read-Host "Longueur d'enregistrement LRECL [Defaut: 80]").Trim()
        if ([string]::IsNullOrWhiteSpace($Lrecl)) { $Lrecl = "80" }

        $Blksize = (Read-Host "Taille de bloc BLKSIZE [Defaut: 27920]").Trim()
        if ([string]::IsNullOrWhiteSpace($Blksize)) { $Blksize = "27920" }

        $Primary = (Read-Host "Espace primaire en pistes (TRACKS) [Defaut: 15]").Trim()
        if ([string]::IsNullOrWhiteSpace($Primary)) { $Primary = "15" }

        $Secondary = (Read-Host "Espace secondaire en pistes (TRACKS) [Defaut: 5]").Trim()
        if ([string]::IsNullOrWhiteSpace($Secondary)) { $Secondary = "5" }

        if ($DsType -eq "PDSE") {
            $SiteAlloc = "SITE DSNTYPE=LIBRARY RECFM=$Recfm LRECL=$Lrecl BLKSIZE=$Blksize TRACKS PRIMARY=$Primary SECONDARY=$Secondary"
        } else {
            $DirBlocks = (Read-Host "Nombre de blocs directory [Defaut: 20]").Trim()
            if ([string]::IsNullOrWhiteSpace($DirBlocks)) { $DirBlocks = "20" }
            $SiteAlloc = "SITE DSNTYPE=PDS RECFM=$Recfm LRECL=$Lrecl BLKSIZE=$Blksize TRACKS PRIMARY=$Primary SECONDARY=$Secondary DIRECTORY=$DirBlocks"
        }

        Write-Host "`nCreation de '$TargetPds' en cours ($SiteAlloc)..." -ForegroundColor Cyan

        $MkOutput = & curl.exe @CurlTls --ssl-reqd -s -S --netrc-file "$NetrcFile" -Q "$SiteAlloc" -Q "MKD '$TargetPds'" "ftp://$ZosHost/" 2>&1

        if ($LASTEXITCODE -ne 0) {
            Write-Host "[ERREUR] Impossible de creer '$TargetPds' : $MkOutput" -ForegroundColor Red
            Remove-Item -LiteralPath $NetrcFile -Force -ErrorAction SilentlyContinue
            Stop-Transfer 1
        } else {
            Write-Host "[OK] Bibliotheque '$TargetPds' creee avec succes." -ForegroundColor Green
        }
    } elseif ($CreateChoice -eq "I") {
        Write-Host "[INFO] Creation ignoree, tentative directe de transfert..." -ForegroundColor Cyan
    } else {
        Write-Host "Transfert annule par l'utilisateur." -ForegroundColor Yellow
        Remove-Item -LiteralPath $NetrcFile -Force -ErrorAction SilentlyContinue
        Stop-Transfer 0
    }
} else {
    Write-Host "[OK] La bibliotheque '$TargetPds' existe deja." -ForegroundColor Green
}

# --- 4. TRANSFERTS ---------------------------------------------------------

Write-Host "`nDebut des transferts FTPS vers $ZosHost ($TargetPds)..." -ForegroundColor Cyan
Write-Host "----------------------------------------------------------------------"

$Iso8859_15_Strict = [System.Text.Encoding]::GetEncoding(
    28605,
    [System.Text.EncoderFallback]::ExceptionFallback,
    [System.Text.DecoderFallback]::ReplacementFallback
)
$Iso8859_15 = [System.Text.Encoding]::GetEncoding(28605)
# Page de codes EBCDIC cible sur z/OS ("IBM-1147" pour Francais + Euro, "IBM-297" pour Francais standard)
$ZosCodePage = "IBM-1147"

$FileIndex = 0
foreach ($File in $Files) {
    $FileIndex++
    if ($MemberName -and $Files.Count -eq 1) {
        $MemberName2 = ($MemberName.Trim().ToUpper())
    } else {
        $MemberName2 = $File.BaseName
        $MemberName2 = $MemberName2.ToUpper()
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

        # Controle 1 : Longueur > 80 colonnes (critique pour JCL / PDS LRECL=80)
        if ($LineText.Length -gt 80) {
            Write-Host "  [ALERTE LRECL] Ligne $LineNum fait $($LineText.Length) caracteres (> 80) : risque de troncature sur z/OS !" -ForegroundColor Yellow
        }

        # Controle 2 : Caracteres incompatibles avec ISO-8859-15
        try {
            $null = $Iso8859_15_Strict.GetBytes($LineText)
        } catch {
            $BadChars = @()
            foreach ($Char in $LineText.ToCharArray()) {
                try {
                    $null = $Iso8859_15_Strict.GetBytes([string]$Char)
                } catch {
                    $BadChars += "'$Char' (U+$(([int]$Char).ToString('X4')))"
                }
            }
            $UniqueBadChars = ($BadChars | Select-Object -Unique) -join ", "
            Write-Host "  [ALERTE ENCODAGE] Ligne $LineNum contient des caracteres non supportes : $UniqueBadChars -> seront remplaces par '?'" -ForegroundColor Yellow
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

} finally {
    Remove-Item -LiteralPath $NetrcFile -Force -ErrorAction SilentlyContinue
}
Write-Host "----------------------------------------------------------------------"
Write-Host "Traitement termine." -ForegroundColor Cyan
[void](Read-Host "`nAppuyez sur Entree pour fermer cette fenetre")
