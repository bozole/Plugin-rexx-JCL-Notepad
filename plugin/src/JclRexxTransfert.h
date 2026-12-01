// JclRexxTransfert.h — envoi du fichier courant vers un PDS z/OS.
#ifndef JCLREXX_TRANSFERT_H
#define JCLREXX_TRANSFERT_H

#include "npp_min.h"

namespace JclRexx {

// Ouvre la fenêtre « Envoyer vers z/OS... » (hôte, utilisateur, PDS cible,
// membre, mot de passe), pré-remplie avec le dernier emplacement utilisé,
// puis lance le script PowerShell zos/Transfert-Zos.ps1 (FTPS curl.exe).
void CmdSendZos(const NppData &npp);

// Ajoute un bouton dans la barre d'outils de Notepad++ (icône dessinée en
// mémoire, variante mode sombre incluse). cmdId = funcItem[X]._cmdID.
// À appeler à la notification NPPN_TBMODIFICATION.
void AddToolbarIcon(const NppData &npp, int cmdId);

} // namespace JclRexx

#endif // JCLREXX_TRANSFERT_H
