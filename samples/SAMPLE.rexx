/* Exemple REXX pour tester la coloration type ISPF
   commentaire multi-lignes avec /* imbrication */ ici */
PARSE ARG dsname
IF dsname = '' THEN dsname = 'DEMO.DATA'
say 'Liste du dataset :' dsname
x = LISTDSI("'"dsname"'")
DO i = 1 TO 10
  say 'Ligne' i 'sur 10 - RC =' rc
END
ALLOC F(IN) DA('"dsname"') SHR REUSE
"EXECIO * DISKR IN (STEM LINES. FINIS"
DO i = 1 TO lines.0
  ligne = lines.i
  IF pos('ERROR', ligne) > 0 THEN say 'Erreur detectee :' ligne
END
ADDRESS ISPEXEC
"VGET (ZUSER) SHARED"
say 'Utilisateur :' zuser
SELECT
  WHEN rc = 0 THEN say 'OK'
  OTHERWISE say 'KO'
END
CALL SUB1 5, 6
EXIT
SUB1:
  PARSE ARG a, b
  RETURN a + b
