/* test_fsm_partie1.c — essai hote de fsm.c, partie I (E5 a E9, E12), routines materielles simulees.
 * gcc -std=gnu11 -Wall -Wextra -I../Core/Inc -o test_fsm_partie1 test_fsm_partie1.c ../Core/Src/fsm.c */
#include <stdio.h>
#include "fsm.h"
#include "lab4.h"

volatile uint32_t estop_flag, ticks_ms, tick_1ms, buzzer_continu, sens_mesure;
volatile uint32_t vitesse_fronts; volatile int32_t enc_count;
volatile uint32_t pir_flag, pir_t_ms, thi_flag;
static uint32_t ccr1, stb, dir, del, estop_brut, bips;

void led_set(uint32_t d) { del = d; }
uint32_t button_raw(uint32_t id) { return id == BTN_ESTOP ? estop_brut : 0u; }
uint32_t motor_set_pwm(uint32_t p) { ccr1 = p > 100u ? 200u : p * 2u; return ccr1; }
uint32_t motor_set_dir(uint32_t d) { dir = d; if (d == MOTOR_ARRET) { ccr1 = 0u; stb = 0u; } else stb = 1u; return 0u; }
void motor_stop_now(void) { ccr1 = 0u; stb = 0u; dir = 0u; }
void buzzer_bip(uint32_t n) { bips += n; }
void buzzer_step(void) {}
uint32_t enc_fronts_vers_rpm_q16(uint32_t f) { return f * 21028u; }

static int echecs;
static void ev(evq_type_t t, uint32_t v) { evq_event_t e = { .type = t, .valeur = v, .t_ms = ticks_ms }; fsm_traiter(&e); }
static void ticks(uint32_t n) { while (n--) { ticks_ms++; fsm_sorties(); } }
static void verifie(int ok, const char *quoi)
{
    const etat_vehicule_t *v = fsm_etat();
    printf("  %-58s %s (etat %u, cause %u, consigne %u, ccr1 %u, stb %u, drapeaux 0x%02X)\n",
           quoi, ok ? "OK  " : "ECHEC", (unsigned)v->etat, (unsigned)v->cause,
           (unsigned)v->consigne_pct, (unsigned)ccr1, (unsigned)stb, (unsigned)v->drapeaux);
    if (!ok) echecs++;
}
#define E (fsm_etat())

int main(void)
{
    fsm_init();
    ev(EV_TOUCH, 0); verifie(E->drapeaux & DRAPEAU_TOUCH, "Touch En : TouchPad autorise (Y3)");
    /* --- E6 : PIR en MANUEL --- */
    ev(EV_CONSIGNE, 80); ev(EV_USER, 0); ticks(1000);
    verifie(E->etat == ETAT_MARCHE_AVANT && pwm_pct > 0, "MANUEL : marche avant, rampe");
    fsm_pir(1); ticks(1);
    verifie(E->etat == ETAT_ARRET_EVENEMENT && E->cause == CAUSE_OBSTACLE && ccr1 == 0 && stb == 0,
            "E6 : PIR haut en marche -> ARRET_EVENEMENT OBSTACLE, CCR1=0, STB=0");
    { uint32_t t; verifie(fsm_arret_obstacle(&t), "E6 : horodatage de CCR1 = 0 disponible"); }
    bips = 0; ticks(1100); verifie(bips >= 2, "E6 : bips repetes toutes les 500 ms");
    ev(EV_TOUCHE, TOUCHE_FN); verifie(E->etat == ETAT_ARRET_EVENEMENT, "E6 : Fn refuse tant que le PIR est haut");
    fsm_pir(0); ticks(1); ev(EV_TOUCHE, TOUCHE_FN);
    verifie(E->etat == ETAT_ARRET && E->cause == CAUSE_AUCUNE, "E6 : PIR a 0 puis Fn -> ARRET");
    ev(EV_USER, 0); ticks(5); verifie(E->etat == ETAT_MARCHE_ARRIERE, "reprise seulement par User (arriere)");
    ev(EV_USER, 0); fsm_pir(1); ticks(2);
    verifie(E->etat == ETAT_ARRET && (E->drapeaux & DRAPEAU_OBSTACLE), "E6 : en ARRET, R2 suit le PIR sans changer d'etat");
    fsm_pir(0); ticks(2);
    /* --- E8 : MANUEL ignore SW1..SW5 --- */
    ev(EV_COMMUT, SW_FEU); verifie(!(E->drapeaux & DRAPEAU_FEU), "E8 : SW1 ignore en MANUEL");
    /* --- passage en AUTONOME --- */
    ev(EV_TOUCHE, TOUCHE_NEXT); verifie(E->mode == MODE_AUTONOME, "E5 : Next/Back en ARRET -> AUTONOME");
    ev(EV_USER, 0); ticks(10);
    verifie(E->consigne_pct == CONSIGNE_AUTO_PCT, "E8 : consigne AUTONOME = 60 % (potentiometre sans effet)");
    ev(EV_TOUCHE, TOUCHE_NEXT); verifie(E->mode == MODE_AUTONOME, "E5 : Next/Back refuse en marche");
    ev(EV_COMMUT, SW_LIMITATION); verifie(E->consigne_pct == LIMITATION_PCT && (E->drapeaux & DRAPEAU_LIMITATION),
            "T8 : SW3 -> limitation a 30 %, Y1");
    ev(EV_COMMUT, SW_FEU); ticks(1);
    verifie(E->etat == ETAT_ARRET_EVENEMENT && E->cause == CAUSE_FEU && ccr1 == 0, "T8 : SW1 -> FEU ROUGE, moteur coupe");
    ev(EV_COMMUT, SW_OBSTACLE); ticks(1);
    verifie(E->cause == CAUSE_OBSTACLE, "T8 : SW2 en plus -> cause OBSTACLE (plus prioritaire)");
    ev(EV_TOUCHE, TOUCHE_FN); verifie(E->etat == ETAT_ARRET_EVENEMENT, "T8 : Fn refuse, causes encore actives");
    ev(EV_COMMUT, SW_OBSTACLE); ev(EV_COMMUT, SW_FEU); ev(EV_TOUCHE, TOUCHE_FN);
    verifie(E->etat == ETAT_ARRET, "T8 : SW2 et SW1 relaches puis Fn -> ARRET");
    ev(EV_USER, 0); ticks(5); ev(EV_COMMUT, SW_FIN);
    verifie(E->etat == ETAT_ARRET && E->cause == CAUSE_FIN && (E->drapeaux & DRAPEAU_FIN), "T8 : SW4 -> FIN, sans acquittement, Y4");
    ev(EV_USER, 0); verifie(E->cause == CAUSE_AUCUNE && !(E->drapeaux & DRAPEAU_FIN), "T8 : FIN effacee au depart suivant");
    /* --- E12 : defaut --- */
    ev(EV_COMMUT, SW_DEFAUT); ticks(1);
    verifie(E->etat == ETAT_ARRET_EVENEMENT && E->cause == CAUSE_DEFAUT && (E->drapeaux & DRAPEAU_DEFAUT), "SW5 -> DEFAUT, R3");
    ev(EV_COMMUT, SW_DEFAUT); ev(EV_TOUCHE, TOUCHE_FN); verifie(E->etat == ETAT_ARRET, "defaut disparu puis Fn -> ARRET");
    ev(EV_DEFAUT, I2C_ADR_LCD); ticks(1);
    verifie(E->etat == ETAT_ARRET_EVENEMENT && E->cause == CAUSE_DEFAUT, "E12 : LCD muet (meme en ARRET) -> DEFAUT");
    ev(EV_DEFAUT, 0); ev(EV_TOUCHE, TOUCHE_FN); verifie(E->etat == ETAT_ARRET, "E12 : LCD retabli puis Fn -> ARRET");
    ev(EV_DEFAUT, I2C_ADR_TOUCHPAD); ticks(1); ev(EV_DEFAUT, 0); ev(EV_TOUCH, 0);
    verifie(E->etat == ETAT_ARRET && (E->drapeaux & DRAPEAU_TOUCH), "E12 : TouchPad muet acquitte par Touch En");
    /* --- E-Stop prioritaire --- */
    ev(EV_USER, 0); ticks(5); ev(EV_COMMUT, SW_FEU); ticks(1); ev(EV_ESTOP, 0); ev(EV_COMMUT, SW_DEFAUT); ticks(2);
    verifie(E->etat == ETAT_ARRET_URGENCE, "E9 : E-Stop pendant un arret -> URGENCE, defaut ignore");
    estop_brut = 1; ev(EV_TOUCHE, TOUCHE_FN); verifie(E->etat == ETAT_ARRET_URGENCE, "E9 : Fn refuse E-Stop maintenu");
    estop_brut = 0; ev(EV_TOUCHE, TOUCHE_FN); ticks(1);
    verifie(E->etat == ETAT_ARRET_EVENEMENT && E->cause == CAUSE_DEFAUT, "acquittement : causes encore actives -> ARRET_EVENEMENT");
    /* --- E7 : humidite --- */
    ev(EV_COMMUT, SW_DEFAUT); ev(EV_COMMUT, SW_FEU); ev(EV_TOUCHE, TOUCHE_FN); ev(EV_COMMUT, SW_LIMITATION);
    ev(EV_USER, 0); ticks(5); verifie(E->consigne_pct == 60u, "AUTONOME sans limitation : 60 %");
    fsm_humidite(720); verifie(E->consigne_pct == 30u && (E->drapeaux & DRAPEAU_LIMITATION), "E7 : humidite 72 % -> 30 %, Y1");
    fsm_humidite(680); verifie(E->consigne_pct == 30u, "E7 : 68 % : hysteresis, limitation maintenue");
    fsm_humidite(640); verifie(E->consigne_pct == 60u, "E7 : 64 % -> limitation levee");
    printf("%d echec(s)\n", echecs);
    return echecs != 0;
}
