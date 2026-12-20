/* Stub de link da libSceMsgDialog.native, a caixa de mensagem do sistema para app de PS5 (o eboot importa pelo nome;
 * o NID sai do nome). Só a assinatura conta. O soname libSceMsgDialog.native.prx faz o ps5-native-tool importar o
 * módulo libSceMsgDialog, biblioteca libSceMsgDialog.native (trecho do aplicar.py no elf_object.cpp); a
 * libSceMsgDialog.sprx sem .native é a de jogo de PS4, que o carregador recusa num app de PS5. */
int sceMsgDialogInitialize(void) { return -1; }                                  /* lDqxaY1UbEo */
int sceMsgDialogOpen(const void *p) { (void)p; return -1; }                      /* b06Hh0DPEaE */
int sceMsgDialogUpdateStatus(void) { return -1; }                                /* 6fIC3XKt2k0 */
int sceMsgDialogGetStatus(void) { return -1; }                                   /* CWVW78Qc3fI */
int sceMsgDialogGetResult(void *r) { (void)r; return -1; }                       /* Lr8ovHH9l6A */
int sceMsgDialogClose(void) { return -1; }                                       /* HTrcDKlFKuM */
int sceMsgDialogTerminate(void) { return -1; }                                   /* ePw-kqZmelo */
int sceMsgDialogProgressBarInc(int a, unsigned b) { (void)a; (void)b; return -1; }            /* Gc5k1qcK4fs */
int sceMsgDialogProgressBarSetValue(int a, unsigned b) { (void)a; (void)b; return -1; }       /* wTpfglkmv34 */
int sceMsgDialogProgressBarSetMsg(int a, const char *b) { (void)a; (void)b; return -1; }      /* 6H-71OdrpXM */
