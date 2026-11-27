/* ---------------------------------------------------------------------------
 * fsm.c — machine à états du véhicule en C (CEG 3536, laboratoire 3)
 *         — CORRIGÉ (remplace fsm.s du laboratoire 2)
 *
 * États et transitions du laboratoire 2, conservés :
 *   EV_USER   : ARRÊT -> AVANT / ARRIÈRE (alternance), AVANT / ARRIÈRE -> ARRÊT
 *   EV_ESTOP  : tout état -> ARRÊT_URGENCE (propulsion déjà coupée par l'ISR)
 *   EV_TOUCH  : en urgence, acquittement si E-Stop relâché ; sinon bascule
 *               touch_enabled + bip court (laboratoire 1, pour le laboratoire 4)
 *   EV_CONSIGNE (valeur = %) : mémorisée ; appliquée seulement en marche (E5)
 *   EV_VITESSE  (valeur = fronts) : conversion par la routine assembleur (E3)
 * Sorties (fsm_sorties, un seul point) : rampe 1 point / 10 ms, DEL (rouge
 * clignotante en urgence), buzzer_step.
 * Les variables etat, touch_enabled, compteur_transitions, consigne_pct et
 * pwm_pct déclarées dans lab1.h / lab2.h sont définies ici (fsm.s retiré).
 *
 * Projet final, partie I (E6, E8, E9, E12) : état ARRÊT_ÉVÉNEMENT et sa cause,
 * mode MANUEL / AUTONOME, événements routiers simulés par SW1 à SW5 (mode
 * AUTONOME seulement), PIR, module I2C muet, limitation (SW3 ou humidité).
 * Priorités (section 4.6) : E-Stop > défaut > obstacle > feu > fin >
 * limitation > consigne. evaluer_causes(), appelée à chaque tick, impose
 * ARRÊT_ÉVÉNEMENT avec la cause active la plus prioritaire ; la sortie exige
 * la disparition de toutes les causes d'arrêt puis Fn (ou Touch En si le
 * TouchPad est le module muet) et ramène en ARRÊT : aucune reprise
 * automatique.
 * ------------------------------------------------------------------------- */
#include "fsm.h"
#include "lab4.h"

/* variables déclarées extern volatile dans lab1.h / lab2.h */
volatile uint32_t etat;
volatile uint32_t touch_enabled;
volatile uint32_t compteur_transitions;
volatile uint32_t consigne_pct;
volatile uint32_t pwm_pct;

static uint32_t consigne_pot;       /* dernière position du potentiomètre (%) */
static uint32_t prochain_sens;      /* 0 : prochain départ en avant           */
static uint32_t rampe_compteur, clignote_compteur, clignote_phase;
static etat_vehicule_t expose;

/* projet final, partie I : mode, vitesse maximale (TouchPad), cause, drapeaux */
static uint32_t mode;               /* MODE_MANUEL ou MODE_AUTONOME            */
static uint32_t plafond_pct;        /* 10..100, 100 après réinitialisation     */
static uint32_t cause;              /* CAUSE_x                                 */

/* événements routiers (bascules des commutateurs, mode AUTONOME) et capteurs */
static uint32_t sw_feu, sw_obstacle, sw_limitation, sw_defaut;
static uint32_t fin_signalee;       /* fin de trajet affichée jusqu'au départ */
static uint32_t pir_niveau;         /* PB9 : 1 = mouvement (main, chaque tick) */
static uint32_t humidite_haute;     /* E7 : > 70 %, hystérésis de 5 points    */
static uint8_t  module_muet;        /* adresse I2C du module muet, 0 sinon     */
static uint8_t  muet_memorise;      /* dernier module muet, jusqu'à l'acquittement */
static uint32_t bip_obstacle_t;     /* bips répétés sur obstacle              */
static uint32_t arret_obstacle_t, arret_obstacle_a_signaler;

static bool autonome(void)        { return mode == MODE_AUTONOME; }
static bool defaut_actif(void)    { return module_muet != 0u || (autonome() && sw_defaut); }
static bool obstacle_actif(void)  { return pir_niveau || (autonome() && sw_obstacle); }
static bool feu_actif(void)       { return autonome() && sw_feu; }
static bool limitation_active(void)
{
    return (autonome() && sw_limitation) || humidite_haute;
}

/* consigne appliquée = min(consigne demandée, plafond) ; la consigne demandée
 * est le potentiomètre en MANUEL et CONSIGNE_AUTO_PCT en AUTONOME (E5, E8) */
static uint32_t consigne_cible(void)
{
    uint32_t demandee = (mode == MODE_AUTONOME) ? CONSIGNE_AUTO_PCT : consigne_pot;
    uint32_t plafond = plafond_pct;
    if (autonome() && limitation_active() && plafond > LIMITATION_PCT) {
        plafond = LIMITATION_PCT;           /* E8 : limitation en AUTONOME     */
    }
    return (demandee < plafond) ? demandee : plafond;
}

static bool en_marche(void)
{
    return etat == ETAT_MARCHE_AVANT || etat == ETAT_MARCHE_ARRIERE;
}

/* acquittement de ARRÊT_URGENCE (Touch En du lab. 3, ou Fn du TouchPad) */
static void acquitter_urgence(void);

static const uint8_t etat_vers_del[5]  = { LED_ROUGE, LED_VERTE, LED_BLEUE, LED_ROUGE, LED_ROUGE };
static const uint8_t etat_vers_dir[5]  = { MOTOR_ARRET, MOTOR_AVANT, MOTOR_ARRIERE, MOTOR_ARRET,
                                           MOTOR_ARRET };
static const uint8_t etat_vers_bips[5] = { 1u, 1u, 2u, 0u, 1u };

static void entree_etat(uint32_t nouvel_etat)
{
    etat = nouvel_etat;
    compteur_transitions++;
    pwm_pct = 0u;                               /* la rampe repart de 0        */
    rampe_compteur = 0u;
    (void)motor_set_dir(etat_vers_dir[nouvel_etat]);  /* accepté : CCR1 = 0   */
    if (nouvel_etat == ETAT_MARCHE_AVANT || nouvel_etat == ETAT_MARCHE_ARRIERE) {
        consigne_pct = consigne_cible();        /* prise en compte au départ   */
    } else {
        consigne_pct = 0u;
    }
    buzzer_bip(etat_vers_bips[nouvel_etat]);
}

/* cause d'arrêt active la plus prioritaire (CAUSE_AUCUNE s'il n'y en a pas) */
static uint32_t cause_arret_active(void)
{
    if (defaut_actif())   { return CAUSE_DEFAUT; }
    if (obstacle_actif()) { return CAUSE_OBSTACLE; }
    if (feu_actif())      { return CAUSE_FEU; }
    return CAUSE_AUCUNE;
}

static void entrer_arret_evenement(uint32_t c)
{
    entree_etat(ETAT_ARRET_EVENEMENT);       /* CCR1 = 0, STB = 0 (motor_set_dir) */
    cause = c;
    bip_obstacle_t = ticks_ms;
    if (c == CAUSE_OBSTACLE) {
        arret_obstacle_t = ticks_ms;         /* E6 : horodatage de CCR1 = 0     */
        arret_obstacle_a_signaler = 1u;
    }
}

/* E6, E8, E9, E12 : appelée à chaque tick et après chaque événement */
static void evaluer_causes(void)
{
    if (etat == ETAT_ARRET_URGENCE) {
        return;                              /* E-Stop : le plus prioritaire    */
    }
    if (defaut_actif() && etat != ETAT_ARRET_EVENEMENT) {
        entrer_arret_evenement(CAUSE_DEFAUT);           /* aussi depuis ARRÊT   */
    } else if (en_marche()) {
        uint32_t c = cause_arret_active();   /* obstacle ou feu, en marche      */
        if (c != CAUSE_AUCUNE) {
            entrer_arret_evenement(c);
        }
    } else if (etat == ETAT_ARRET_EVENEMENT) {
        uint32_t c = cause_arret_active();   /* une cause plus prioritaire      */
        if (c > cause) {                     /* remplace la cause affichée      */
            cause = c;                       /* (CAUSE_x par priorité croissante) */
        }
    }
}

/* sortie de ARRÊT_ÉVÉNEMENT : toutes les causes disparues, puis acquittement */
static void acquitter_evenement(void)
{
    if (cause_arret_active() == CAUSE_AUCUNE) {
        cause = CAUSE_AUCUNE;
        muet_memorise = 0u;
        entree_etat(ETAT_ARRET);
    }
}

void fsm_init(void)
{
    touch_enabled = 0u;
    mode = MODE_MANUEL;
    plafond_pct = 100u;
    cause = CAUSE_AUCUNE;
    sw_feu = sw_obstacle = sw_limitation = sw_defaut = fin_signalee = 0u;
    pir_niveau = humidite_haute = 0u;
    module_muet = muet_memorise = 0u;
    arret_obstacle_a_signaler = 0u;
    compteur_transitions = 0u;
    consigne_pot = 0u;
    prochain_sens = 0u;
    clignote_compteur = clignote_phase = 0u;
    expose.vitesse_rpm_q16 = 0u;
    expose.sens = SENS_IMMOBILE;
    (void)motor_set_dir(MOTOR_ARRET);
    etat = ETAT_ARRET;
    pwm_pct = 0u;
    consigne_pct = 0u;
    compteur_transitions = 0u;                  /* fsm_init ne compte pas      */
    fsm_sorties();
}

void fsm_traiter(const evq_event_t *e)
{
    switch (e->type) {
    case EV_ESTOP:
        motor_stop_now();                       /* redondant avec l'ISR        */
        pwm_pct = 0u;
        consigne_pct = 0u;
        buzzer_continu = 1u;
        clignote_compteur = 0u;
        clignote_phase = 1u;
        if (etat != ETAT_ARRET_URGENCE) {
            etat = ETAT_ARRET_URGENCE;
            compteur_transitions++;
        }
        break;

    case EV_USER:
        if (etat == ETAT_ARRET) {
            cause = CAUSE_AUCUNE;               /* « FIN » s'efface au départ  */
            fin_signalee = 0u;
            entree_etat(prochain_sens ? ETAT_MARCHE_ARRIERE : ETAT_MARCHE_AVANT);
            prochain_sens ^= 1u;
        } else if (etat == ETAT_MARCHE_AVANT || etat == ETAT_MARCHE_ARRIERE) {
            entree_etat(ETAT_ARRET);
        }
        /* ARRÊT_URGENCE : User ignoré (E9) */
        break;

    case EV_TOUCH:
        if (etat == ETAT_ARRET_URGENCE) {
            acquitter_urgence();                /* secours du lab. 3 (E9)      */
        } else if (etat == ETAT_ARRET_EVENEMENT && cause == CAUSE_DEFAUT
                   && muet_memorise == I2C_ADR_TOUCHPAD) {
            acquitter_evenement();              /* E12 : TouchPad muet -> Touch En */
        } else {
            touch_enabled ^= 1u;                /* laboratoire 1, pour le lab. 4 */
            buzzer_bip(1u);
        }
        break;

    case EV_CONSIGNE:
        consigne_pot = (e->valeur > 100u) ? 100u : e->valeur;
        if (en_marche()) {
            consigne_pct = consigne_cible();    /* suivi en marche, plafonné   */
        }
        break;
    case EV_TOUCHE:                             /* déjà filtré par touch_enabled (main) */
        if (e->valeur <= 9u) {                  /* 1..9 : 10..90 % ; 0 : 100 % (E5) */
            plafond_pct = (e->valeur == 0u) ? 100u : e->valeur * 10u;
            if (en_marche()) {
                consigne_pct = consigne_cible();/* rejoint par la rampe        */
            }
            buzzer_bip(1u);
        } else if (e->valeur == (uint32_t)TOUCHE_FN) {
            if (etat == ETAT_ARRET_URGENCE) {
                acquitter_urgence();            /* Fn s'ajoute à Touch En (E9) */
            } else if (etat == ETAT_ARRET_EVENEMENT) {
                acquitter_evenement();          /* E6, E9 : cause disparue + Fn */
            }
            buzzer_bip(1u);
        } else if (e->valeur == (uint32_t)TOUCHE_NEXT) {
            if (etat == ETAT_ARRET) {           /* bascule acceptée en ARRÊT seulement */
                mode = (mode == MODE_MANUEL) ? MODE_AUTONOME : MODE_MANUEL;
                sw_feu = sw_obstacle = sw_limitation = sw_defaut = 0u;
                buzzer_bip(1u);
            }
        }
        break;

    case EV_COMMUT:                             /* E8 : SW1 à SW5, mode AUTONOME */
        if (!autonome()) {
            break;                              /* ignorés en mode MANUEL      */
        }
        switch (e->valeur) {
        case SW_FEU:        sw_feu ^= 1u;        break;
        case SW_OBSTACLE:   sw_obstacle ^= 1u;   break;
        case SW_DEFAUT:     sw_defaut ^= 1u;     break;
        case SW_LIMITATION:
            sw_limitation ^= 1u;
            if (en_marche()) {
                consigne_pct = consigne_cible();/* rejointe par la rampe       */
            }
            break;
        case SW_FIN:                            /* fin de trajet, en marche    */
            if (en_marche()) {
                entree_etat(ETAT_ARRET);        /* sans acquittement           */
                cause = CAUSE_FIN;              /* « FIN », DEL Y4             */
                fin_signalee = 1u;
            }
            break;
        default:
            break;
        }
        break;

    case EV_DEFAUT:                             /* E12 : valeur = adresse, 0 = rétabli */
        module_muet = (uint8_t)e->valeur;
        if (module_muet != 0u) {
            muet_memorise = module_muet;        /* Touch En si c'est le TouchPad */
        }
        break;

    case EV_VITESSE:
        expose.vitesse_rpm_q16 = enc_fronts_vers_rpm_q16(e->valeur);  /* E3 */
        expose.sens = sens_mesure;
        break;

    default:
        break;
    }
    evaluer_causes();
}

/* E6 : niveau de PB9, lu par main à chaque tick (R2 suit le PIR en ARRÊT) */
void fsm_pir(uint32_t niveau)
{
    pir_niveau = niveau ? 1u : 0u;
}

/* E7 : humidité en 0,1 % ; limitation au-delà de 70 %, levée sous 65 % */
void fsm_humidite(uint32_t h_x10)
{
    uint32_t avant = humidite_haute;
    if (h_x10 >= HUM_SEUIL_PCT * 10u) {
        humidite_haute = 1u;
    } else if (h_x10 < (HUM_SEUIL_PCT - HUM_HYSTERESIS_PCT) * 10u) {
        humidite_haute = 0u;
    }
    if (humidite_haute != avant && en_marche()) {
        consigne_pct = consigne_cible();
    }
}

/* E6 : instant où CCR1 = 0 a été imposé par un obstacle (une seule fois) */
bool fsm_arret_obstacle(uint32_t *t_ms)
{
    if (!arret_obstacle_a_signaler) {
        return false;
    }
    arret_obstacle_a_signaler = 0u;
    *t_ms = arret_obstacle_t;
    return true;
}

static void acquitter_urgence(void)
{
    if (button_raw(BTN_ESTOP) == 0u) {          /* E-Stop relâché              */
        buzzer_continu = 0u;
        cause = CAUSE_AUCUNE;
        entree_etat(ETAT_ARRET);                /* une cause encore active      */
                                                /* ramène en ARRÊT_ÉVÉNEMENT    */
    }
}

static void rampe(void)
{
    if (etat != ETAT_MARCHE_AVANT && etat != ETAT_MARCHE_ARRIERE) {
        return;
    }
    if (++rampe_compteur < RAMPE_PAS_MS) {
        return;
    }
    rampe_compteur = 0u;
    if (pwm_pct < consigne_pct) {
        pwm_pct++;
    } else if (pwm_pct > consigne_pct) {
        pwm_pct--;
    } else {
        return;
    }
    (void)motor_set_pwm(pwm_pct);
}

void fsm_sorties(void)
{
    evaluer_causes();
    if (etat == ETAT_ARRET_EVENEMENT && cause == CAUSE_OBSTACLE
        && (ticks_ms - bip_obstacle_t) >= BIP_OBSTACLE_MS) {
        bip_obstacle_t += BIP_OBSTACLE_MS;      /* E6 : 100 ms toutes les 500 ms */
        buzzer_bip(1u);
    }
    rampe();
    if (etat == ETAT_ARRET_URGENCE) {
        if (++clignote_compteur >= CLIGNOTEMENT_DEMI_MS) {
            clignote_compteur = 0u;
            clignote_phase ^= 1u;
        }
        led_set(clignote_phase ? LED_ROUGE : LED_AUCUNE);
    } else if (etat <= ETAT_ARRET_EVENEMENT) {
        led_set(etat_vers_del[etat]);           /* ARRÊT_ÉVÉNEMENT : rouge     */
    }
    buzzer_step();
}

const etat_vehicule_t *fsm_etat(void)
{
    expose.etat = etat;
    expose.consigne_pct = consigne_pct;
    expose.pwm_pct = pwm_pct;
    expose.transitions = compteur_transitions;
    expose.mode = mode;
    expose.cause = cause;
    expose.plafond_pct = plafond_pct;
    expose.drapeaux = (touch_enabled       ? DRAPEAU_TOUCH      : 0u)
                    | (limitation_active() ? DRAPEAU_LIMITATION : 0u)
                    | (fin_signalee        ? DRAPEAU_FIN        : 0u)
                    | (feu_actif()         ? DRAPEAU_FEU        : 0u)
                    | (obstacle_actif()    ? DRAPEAU_OBSTACLE   : 0u)
                    | (defaut_actif()      ? DRAPEAU_DEFAUT     : 0u);
    return &expose;
}
