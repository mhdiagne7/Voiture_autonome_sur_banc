/* ---------------------------------------------------------------------------
 * main.c — programme principal en C (CEG 3536, laboratoire 3) — CORRIGÉ
 *
 * Remplace main.s : initialise la couche assembleur (laboratoires 1 et 2),
 * puis les pilotes C (ADC/DMA, LPUART1, DWT), et exécute une boucle cadencée
 * par tick_1ms (E1, E10) :
 *   production d'événements (boutons, E-Stop, encodeur, consigne, télémétrie)
 *   -> consommation par la machine à états -> sorties -> émission série.
 * Commandes série facultatives (un caractère) : z = remise à zéro des
 * compteurs ; t = 40 événements de test (saturation de la file, E12) ;
 * q = autotest de la file (E11) ; b = banc de comparaison L3-A (en ARRÊT).
 *
 * Projet final, partie I : bus I2C (TouchPad, LCD, rétroéclairage, deux
 * extenseurs), interruptions PIR et THI. Répartiteur du bus : au plus UNE
 * transaction I2C par tick, par ordre de priorité (énoncé 4.7) : TouchPad si
 * thi_flag, commutateurs toutes les 10 ms, DEL si l'image a changé, une
 * adresse du balayage demandé par « i », puis un pas du LCD.
 * Commandes ajoutées : x = banc de trame_xor8 ; f = autotest du tableau de
 * bord ; i = nouveau balayage du bus ; d = LCD simulé absent 2 s (E12) ;
 * k = relevé de la table des touches (ligne K,<état des 12 électrodes>).
 * ------------------------------------------------------------------------- */
#include "stm32l552xx.h"
#include "lab3.h"
#include "evq.h"
#include "evq_test.h"
#include "acq.h"
#include "adc_dma.h"
#include "telem.h"
#include "fsm.h"
#include "bench_l3a.h"
#include "lab4.h"
#include "i2c.h"
#include "ioexp.h"
#include "lcd.h"
#include "touchpad.h"
#include "spi.h"
#include "env.h"
#include "l4a_defaut.h"

/* Composante L4-A : 1 = pilote de TouchPad défectueux (l4a_defaut.c) à la
 * place de celui de l'équipe (touchpad.c). Laisser à 0 en fonctionnement.   */
#ifndef L4A_ACTIF
#define L4A_ACTIF 0
#endif
#if L4A_ACTIF
#define TP_INIT()   l4a_tp_init()
#define TP_LIRE(p)  l4a_tp_lire(p)
#else
#define TP_INIT()   tp_init()
#define TP_LIRE(p)  tp_lire(p)
#endif
#include "tableau.h"
#include "tableau_test.h"
#include "somme_test.h"

/* tampon DMA : ADC_N_MOY échantillons par voie, entrelacés IN1, IN2, ... */
static volatile uint16_t tampon_adc[ADC_N_VOIES * ADC_N_MOY];
static acq_t acq_pot;      /* potentiomètre : 0..100 %                        */
static acq_t acq_temp;     /* température : dixièmes de degré Celsius         */

volatile uint32_t compteur_pas;          /* passages dans la boucle (watch)    */

/* ---- projet final, partie I ------------------------------------------- */
static ioexp_t      x_del, x_commut;    /* deux instances de l'objet extenseur */
static env_mesure_t mesure_env;         /* capteur environnemental (séance 2)  */
static uint8_t      adresses[16];       /* résultat du balayage du bus         */
static uint16_t     tp_avant;           /* dernier état des 12 électrodes lu   */
static uint8_t      sw_stable, sw_candidat; /* anti-rebond des commutateurs    */
static uint32_t     sw_t_candidat;
static uint32_t     scan_adr, scan_n;   /* balayage réparti (commande « i »)   */
static uint32_t     releve_touches;     /* commande « k »                      */
volatile uint32_t   ticks_perdus;       /* ticks manqués par la boucle (E11)   */
volatile uint32_t   boucle_max_cycles;  /* plus long tour de boucle (DWT, « p ») */
volatile uint32_t   touches_refusees;   /* touches sans autorisation (E4)      */

void SystemInit(void)
{
    /* horloge MSI 4 MHz de la réinitialisation : rien à faire (HORLOGE_HZ_C) */
}

static void dwt_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0u;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static void reponse_u32(const char *etiquette, uint32_t v)
{
    char ligne[48];
    char *p = ligne;
    while (*etiquette) *p++ = *etiquette++;
    p = telem_fmt_u32(p, v);
    *p++ = '\r'; *p++ = '\n'; *p = '\0';
    telem_put(ligne);
}

/* Lecture du TouchPad sur THI : un seul nouvel appui produit EV_TOUCHE si le
 * TouchPad est autorisé ; sinon la touche est comptée et « VERROU » affiché. */
static void touchpad_service(uint32_t t)
{
    uint16_t apres;
    int32_t touche;

    if (!TP_LIRE(&apres)) {
        return;
    }
    if (releve_touches && apres != tp_avant) {
        char ligne[24], *p = ligne;
        *p++ = 'K'; *p++ = ',';
        p = telem_fmt_u32(p, apres);
        *p++ = '\r'; *p++ = '\n'; *p = '\0';
        telem_put(ligne);
    }
    touche = tp_touche(tp_avant, apres);
    tp_avant = apres;
    if (touche < 0) {
        return;                         /* relâchement, ou plusieurs touches   */
    }
    if (touch_enabled) {
        evq_push(EV_TOUCHE, (uint32_t)touche, t);
    } else {
        touches_refusees++;
        tableau_verrou();
    }
}

/* Commutateurs toutes les 10 ms, anti-rebond de COMMUT_ANTIREBOND_MS (30 ms) :
 * un état n'est retenu qu'après être resté identique pendant 30 ms ; chaque
 * nouvel appui retenu produit UN EV_COMMUT (1 à 8), aucun au relâchement.    */
static void commutateurs_service(uint32_t t)
{
    uint8_t lu, brut;

    if (!ioexp_lire(&x_commut, &lu)) {
        return;
    }
    brut = (uint8_t)~lu;                /* bit à 1 = commutateur enfoncé       */
    if (brut != sw_candidat) {
        sw_candidat = brut;
        sw_t_candidat = t;
    } else if (brut != sw_stable && (t - sw_t_candidat) >= COMMUT_ANTIREBOND_MS) {
        uint8_t nouveaux = (uint8_t)(brut & ~sw_stable);
        sw_stable = brut;
        for (uint32_t i = 0u; i < 8u; i++) {
            if (nouveaux & (1u << i)) {
                evq_push(EV_COMMUT, i + 1u, t);
            }
        }
    }
}

int main(void)
{
    uint32_t debut_fenetre, debut_telem, debut_tableau;
    int32_t  derniere_consigne = -1;
    evq_event_t e;

    /* couche assembleur (sorties en état sûr avant les interruptions) */
    gpio_init();
    buzzer_init();
    motor_init();
    encoder_init();
    estop_init();
    systick_init(1000u);
    /* couche C */
    dwt_init();
    evq_init();
    adc_dma_init(tampon_adc, ADC_N_MOY);
    /* potentiomètre : % = mv x 100 / 3300 ; version 2 : zone morte 3 %, hystérésis 2 */
    acq_init(&acq_pot, &tampon_adc[0], ADC_N_VOIES, ADC_N_MOY, 100, (int32_t)ADC_VREF_MV, 0);
    acq_config_filtre(&acq_pot, CONSIGNE_HYSTERESIS, POT_ZONE_MORTE_PCT, 0, 100);
    /* température : t10 = (mv - MV_REF) x (-10900) / 1000 ... en dixièmes :
     * t10 = mv x (-10000) / 10900 + (C10_REF + MV_REF x 10000 / 10900)        */
    acq_init(&acq_temp, &tampon_adc[1], ADC_N_VOIES, ADC_N_MOY,
             -10000, -TEMP_PENTE_UV_PAR_C,
             TEMP_C10_REF + (TEMP_MV_REF * 10000) / (-TEMP_PENTE_UV_PAR_C));
    telem_init(TELEM_BAUDS);
    fsm_init();
    telem_entete();

    /* projet final, partie I : bus I2C et modules (avant la boucle, les
     * transactions peuvent s'enchaîner) */
    i2c_init();
    exti_l4_init();
    scan_n = i2c_scan(adresses, sizeof adresses);
    telem_balayage(adresses, scan_n);               /* ligne I,... (E1)        */
    ioexp_init(&x_del, I2C_ADR_DEL);
    ioexp_init(&x_commut, I2C_ADR_COMMUT);
    (void)ioexp_ecrire(&x_commut, 0xFFu);           /* broches en entrée       */
    (void)ioexp_ecrire(&x_del, 0xFFu);              /* huit DEL éteintes       */
    (void)TP_INIT();
    (void)TP_LIRE(&tp_avant);                       /* retire une demande THI  */
    thi_flag = 0u;
    lcd_init();
    tableau_init();
    spi_init();                                     /* E7 : SPI1 et capteur   */
    (void)env_init();                               /* identifiant 0x61, coefficients */
    scan_adr = 0u;                                  /* aucun balayage en cours */

    debut_fenetre = debut_telem = debut_tableau = ticks_ms;
    for (;;) {
        if (tick_1ms == 0u) {
            continue;                                   /* attente du tick    */
        }
        tick_1ms = 0u;
        uint32_t cyc_debut = DWT->CYCCNT;
        compteur_pas++;
        uint32_t t = ticks_ms;
        {
            static uint32_t t_precedent;
            if (compteur_pas > 1u && (t - t_precedent) > 1u) {
                ticks_perdus += (t - t_precedent) - 1u;   /* tick manqué (E11) */
            }
            t_precedent = t;
        }

        /* --- producteurs d'événements --- */
        if (button_pressed(BTN_USER))  { evq_push(EV_USER, 0u, t); }
        if (button_pressed(BTN_TOUCH)) { evq_push(EV_TOUCH, 0u, t); }
        if (estop_flag) {
            estop_flag = 0u;
            motor_stop_now();                           /* redondant avec l'ISR */
            evq_push(EV_ESTOP, 0u, t);
        }
        /* fenêtre et période mesurées sur ticks_ms : elles restent justes même
         * si un tour de boucle dépasse 1 ms                                    */
        if ((t - debut_fenetre) >= FENETRE_VITESSE_MS) {
            debut_fenetre += FENETRE_VITESSE_MS;
            uint32_t fronts = encoder_read(&sens_mesure);
            evq_push(EV_VITESSE, fronts, t);
        }
        int32_t c = acq_valeur(&acq_pot);
        if (c != derniere_consigne) {
            derniere_consigne = c;
            evq_push(EV_CONSIGNE, (uint32_t)c, t);
        }
        if ((t - debut_telem) >= TELEM_PERIODE_MS) {
            debut_telem += TELEM_PERIODE_MS;
            evq_push(EV_TELEM, 0u, t);
        }
        adc_dma_step();
        if (pir_flag) {                                 /* PIR (E6) : front filtré */
            pir_flag = 0u;
            evq_push(EV_PIR, 1u, pir_t_ms);
        }
        fsm_pir((GPIOB->IDR & GPIO_IDR_ID9) ? 1u : 0u); /* E6 : niveau de PB9     */
        {
            static uint8_t muet_precedent;              /* E12 : module muet      */
            uint8_t muet = i2c_module_muet();
            if (muet != muet_precedent) {
                muet_precedent = muet;
                evq_push(EV_DEFAUT, muet, t);           /* adresse, ou 0 = rétabli */
            }
        }
        env_step();                                     /* E7 : SPI, hors budget I2C */
        if (env_mesure(&mesure_env)) {
            fsm_humidite(mesure_env.h_x10);             /* limitation au-delà de 70 % */
        }

        /* --- répartiteur du bus I2C : au plus une transaction par tick --- */
        {
            static uint32_t commut_compteur, thi_scrutation;
            uint8_t image = (uint8_t)~tableau_image_del();  /* niveau bas = allumée */

            if (++thi_scrutation >= 100u) {             /* secours : THI resté bas */
                thi_scrutation = 0u;
                if ((GPIOB->IDR & GPIO_IDR_ID6) == 0u) {
                    thi_flag = 1u;
                }
            }
            if (++commut_compteur > COMMUT_PERIODE_MS) {
                commut_compteur = COMMUT_PERIODE_MS;    /* en attente de son tour */
            }
            if (thi_flag) {
                thi_flag = 0u;
                touchpad_service(t);
            } else if (commut_compteur >= COMMUT_PERIODE_MS) {
                commut_compteur = 0u;
                commutateurs_service(t);
            } else if (!ioexp_a_jour(&x_del, image)) {
                (void)ioexp_ecrire(&x_del, image);
            } else if (scan_adr != 0u) {                /* balayage « i » réparti */
                if (i2c_sonder((uint8_t)scan_adr) && scan_n < sizeof adresses) {
                    adresses[scan_n++] = (uint8_t)scan_adr;
                }
                if (++scan_adr > 0x77u) {
                    scan_adr = 0u;
                    telem_balayage(adresses, scan_n);
                }
            } else {
                lcd_step();
            }
        }

        /* --- commandes série facultatives --- */
        int rx = telem_rx();
        if (rx == 'z') {
            evq_init();
            derniere_consigne = -1;
            telem_put("Z,ok\r\n");
        } else if (rx == 't') {
            for (uint32_t i = 0u; i < 40u; i++) { evq_push(EV_TEST, i, t); }
        } else if (rx == 'q') {
            reponse_u32("Q,echecs=", evq_autotest());
        } else if (rx == 'b') {
            if (etat == ETAT_ARRET) {
                reponse_u32("B,ecarts=", bench_l3a());
                reponse_u32("B,cycles_asm=", bench_cycles_asm);
                reponse_u32("B,cycles_c=", bench_cycles_c);
            } else {
                telem_put("B,refuse (ARRET requis)\r\n");
            }
        } else if (rx == 'a') {
            reponse_u32("A,pot_brut=", acq_brut(&acq_pot));
            reponse_u32("A,pot_mv=", acq_mv(&acq_pot));
            reponse_u32("A,temp_brut=", acq_brut(&acq_temp));
            reponse_u32("A,temp_mv=", acq_mv(&acq_temp));
            reponse_u32("A,tours_dma=", adc_dma_tours());
        } else if (rx == 'x') {
            reponse_u32("X,echecs=", somme_autotest());
        } else if (rx == 'f') {
            reponse_u32("F,echecs=", tableau_autotest());
        } else if (rx == 'i') {
            scan_n = 0u;
            scan_adr = 0x08u;                           /* une adresse par tick   */
        } else if (rx == 'd') {
            i2c_simuler_absence(I2C_ADR_LCD, ABSENCE_SIMULEE_MS);
        } else if (rx == 'k') {
            releve_touches ^= 1u;
            telem_put(releve_touches ? "K,releve actif\r\n" : "K,releve arrete\r\n");
        } else if (rx == 'v') {
            /* T7 : identifiant du capteur (0x61 = 97 attendu) et dernière mesure */
            reponse_u32("V,identifiant=", env_identifiant());
            reponse_u32("V,mesures=", env_nb_mesures());
            reponse_u32("V,t_x10=", (uint32_t)mesure_env.t_c10);
            reponse_u32("V,h_x10=", mesure_env.h_x10);
            reponse_u32("V,p_x10=", mesure_env.p_hpa_x10);
            reponse_u32("V,module_muet=", i2c_module_muet());
        } else if (rx == 'p') {
            /* E11 : plus long tour de boucle depuis le dernier « p » (4 000
             * cycles = 1 ms à 4 MHz) et ticks perdus, puis remise à zéro.    */
            reponse_u32("P,boucle_max_cycles=", boucle_max_cycles);
            reponse_u32("P,ticks_perdus=", ticks_perdus);
            boucle_max_cycles = 0u;
            ticks_perdus = 0u;
        } else if (rx == 'w') {
            /* Essai T1 (commande d'essai, ponctuelle) : durée d'une écriture de
             * deux octets de données (commande LCD 0x0C, sans effet visible) au
             * compteur DWT, puis écriture vers une adresse inoccupée (NACK). */
            static const uint8_t lcd_allume[2] = { 0x80u, 0x0Cu };
            uint32_t e0 = i2c_erreurs();
            uint32_t d0 = DWT->CYCCNT;
            i2c_statut_t s1 = i2c_ecrire(I2C_ADR_LCD, lcd_allume, 2u);
            uint32_t cycles = DWT->CYCCNT - d0;
            i2c_statut_t s2 = i2c_ecrire(0x10u, 0, 0u);
            reponse_u32("W,cycles=", cycles);
            reponse_u32("W,us=", cycles / (HORLOGE_HZ_C / 1000000u));
            reponse_u32("W,statut_ecriture=", (uint32_t)s1);
            reponse_u32("W,statut_adresse_vide=", (uint32_t)s2);
            reponse_u32("W,erreurs_ajoutees=", i2c_erreurs() - e0);
            reponse_u32("W,busy=", (I2C2->ISR & I2C_ISR_BUSY) ? 1u : 0u);
        }

        /* --- consommateur : machine à états --- */
        while (evq_pop(&e)) {
            if (e.type == EV_TELEM) {
                mesure_env.ta_c10 = acq_valeur(&acq_temp);   /* page des capteurs */
                tableau_env(&mesure_env);
                telem_trame(fsm_etat(), mesure_env.ta_c10, evq_total(), evq_debordements(),
                            &mesure_env, i2c_erreurs(), ticks_perdus);
            } else {
                if (e.type == EV_TOUCHE || e.type == EV_PIR || e.type == EV_COMMUT ||
                    e.type == EV_ESTOP  || e.type == EV_DEFAUT) {
                    telem_evenement(&e);                /* ligne E,... (E10)      */
                }
                if (e.type == EV_COMMUT && e.valeur == SW_PAGE) {
                    tableau_page_basculer();            /* SW8 : page du LCD (E3) */
                }
                fsm_traiter(&e);
            }
        }
        fsm_sorties();
        {
            uint32_t t_arret;                           /* E6 : E,<t>,9,2 = CCR1 = 0 */
            if (fsm_arret_obstacle(&t_arret)) {
                evq_event_t ea = { .type = EV_PIR, .valeur = 2u, .t_ms = t_arret };
                telem_evenement(&ea);
            }
        }
        /* tableau de bord toutes les TABLEAU_PERIODE_MS (20 Hz, E3 en exige 2) :
         * le formatage des deux lignes à chaque tick allongeait la boucle     */
        if ((t - debut_tableau) >= TABLEAU_PERIODE_MS) {
            debut_tableau += TABLEAU_PERIODE_MS;
            tableau_step();                             /* texte, couleur, DEL    */
        }
        telem_step();
        {
            uint32_t duree = DWT->CYCCNT - cyc_debut;
            if (duree > boucle_max_cycles) {
                boucle_max_cycles = duree;
            }
        }
    }
}
