/* ---------------------------------------------------------------------------
 * telem.h — télémétrie LPUART1 (port COM virtuel du ST-LINK)
 *           (CEG 3536, laboratoire 3, E10)
 * Émission par file logicielle vidée à chaque tick (non bloquante) ;
 * réception facultative d'un caractère de commande.
 * ------------------------------------------------------------------------- */
#ifndef TELEM_H
#define TELEM_H

#include <stdint.h>
#include <stdbool.h>
#include "lab3.h"
#include "lab4.h"
#include "evq.h"

void telem_init(uint32_t bauds);
bool telem_put(const char *s);          /* false si la file d'émission est pleine */
void telem_step(void);                  /* à appeler chaque tick : vide la file   */
int  telem_rx(void);                    /* caractère reçu, ou -1                  */
void telem_entete(void);                /* ligne H,... (E1)                        */
/* ligne T,... (E10) : colonnes du laboratoire 3, puis mode, cause,
 * plafond_pct, env_t_x10, env_h_x10, env_p_x10, i2c_erreurs, ticks_perdus,
 * terminée par *HH (OU exclusif de tout ce qui précède l'astérisque).
 * m peut être nul : les trois colonnes env_* valent alors 0.                  */
void telem_trame(const etat_vehicule_t *v, int32_t temp_c_x10,
                 uint32_t nb_evenements, uint32_t debordements,
                 const env_mesure_t *m, uint32_t i2c_erreurs, uint32_t ticks_perdus);
/* ligne E,<ticks_ms>,<type>,<valeur>*HH pour un événement consommé (E10) */
void telem_evenement(const evq_event_t *e);
/* ligne I,<n>,<adr>,...*HH du balayage du bus (E1) */
void telem_balayage(const uint8_t *adresses, uint32_t n);
uint32_t telem_pertes(void);            /* caractères refusés (file pleine)       */

/* utilitaires de formatage entier (pas de printf sur la cible) */
char *telem_fmt_u32(char *p, uint32_t v);
char *telem_fmt_i32(char *p, int32_t v);

#endif /* TELEM_H */
