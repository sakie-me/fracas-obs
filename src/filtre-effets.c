/*
fracas-obs
Copyright (C) 2026 FLRNCE

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

// Le filtre principal : écoute une source audio d'OBS, l'analyse en direct (analyse.c) et déforme l'image qu'il
// filtre. Deux passes, comme le set : la couche (formes + réinjection de l'image précédente) dans une texture
// flottante, puis la composition sur l'image avec les impacts et la corruption.

#include <obs-module.h>
#include <plugin-support.h>
#include "panneau-effets.h"
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#include <util/threading.h>
#include <util/platform.h>
#include <util/dstr.h>
#include <math.h>
#include <string.h>

#include "analyse.h"

#define COULEUR_DEFAUT 0xFF0F0DE6 // rouge du set (0.9, 0.05, 0.06), format OBS 0xAABBGGRR
#define NB_TRAMES 128             // historique d'analyse : ~2 s, pour le décalage audio
#define LISSAGE_ONDE .85f
#define PETIT_L 64                // image réduite pour lire sa couleur dominante (couleur automatique)
#define PETIT_H 36         // part de l'image précédente dans l'onde quand ça envoie (le fil ondule au lieu de sauter)

static const struct vec4 ROUGE = {{{.9f, .05f, .06f, 1.f}}};

// les effets, dans l'ordre des réglages ; les noms servent de clés de réglage et de paramètres de shader
enum {
	E_FIL,
	E_CERCLE,
	E_CENDRES,
	E_ECLAIRS,
	E_RAYONS,
	E_FISSURES,
	E_CABLE,
	E_SCANNER,
	E_LED,
	E_BRULURE,
	E_DATAMOSH,
	E_IMPACTS,
	E_CORRUPTION,
	NB_EFFETS
};
static const char *CLES[NB_EFFETS] = {"fil",     "cercle", "cendres", "eclairs",  "rayons",  "fissures",  "cable",
				      "scanner", "led",    "brulure", "datamosh", "impacts", "corruption"};
static const bool DEFAUTS[NB_EFFETS] = {true,  true,  false, false, false, false, false,
					false, false, true,  false, true,  false};

// Préréglages par genre (v1). Ils cochent les effets et règlent nervosité, recul et voile ; l'utilisateur peut tout
// retoucher ensuite. Jamais la corruption d'office : elle doit rester rare.
struct prereglage {
	const char *cle;
	bool effets[NB_EFFETS];
	int nervosite, recul, voile;
	bool coups_larges;
};
static const struct prereglage PREREGLAGES[] = {
	// fil cercle cendres éclairs rayons fissures câble scanner LED brûlure datamosh impacts corruption
	// (retours de test, 04/11 : l'oscillo pour les sets qui envoient, le scanner réagit très bien en house)
	{"house",
	 {false, false, true, false, true, false, false, true, false, true, false, false, false},
	 1,
	 50,
	 100,
	 false},
	{"techno",
	 {true, true, false, true, true, false, false, false, false, true, false, true, false},
	 5,
	 60,
	 90,
	 false},
	{"bass", {false, false, false, true, true, false, true, false, true, true, false, true, false}, 8, 45, 85, true},
	{"jcore", {true, true, false, true, true, true, false, false, false, true, true, true, false}, 10, 35, 75, false},
};
#define NB_PREREGLAGES (sizeof(PREREGLAGES) / sizeof(PREREGLAGES[0]))

// le curseur de fréquence n'a de sens que pour les effets qui se déclenchent ; le fil et le cercle sont toujours là
static bool a_frequence(int e)
{
	return e == E_ECLAIRS || e == E_RAYONS || e == E_FISSURES;
}

#define NB_ECLAIRS 4
#define SCAN_L 258 // 256 points de l'onde, l'amplitude, l'âge
#define SCAN_H 48
#define NB_FISSURES 3
#define FLASH_MIN .34f     // écart minimal entre deux flashs (éclairs et rayons confondus) : 3 par seconde au plus
#define ECLAIR_LONG_MIN .5f // jamais plus court que la moitié de la hauteur de l'écran
// forme d'un éclair, calculée une fois à sa naissance (et non plus pour chaque pixel par le shader) :
// tronc 41 points, puis 4 branches de 21 points suivies de leur sous-branche de 13 points
#define TRACE_TRONC 41
#define TRACE_BRANCHE 34
#define TRACE_N (TRACE_TRONC + 4 * TRACE_BRANCHE)
struct eclair {
	float age, graine, force; // force 0 : emplacement libre
	float ax, ay, bx, by;     // départ et arrivée, repère écran (hauteur 1, y vers le haut)
};

struct filtre {
	obs_source_t *context;
	gs_effect_t *e_couche, *e_impact;
	gs_texture_t *t_onde, *t_eclairs;
	gs_texrender_t *entree, *couches[2], *petit;
	gs_stagesurf_t *lecture;
	bool lecture_prete;
	int compte_images;
	int cur;
	uint32_t w, h;

	// son : capture sur le fil audio d'OBS, lecture sur le fil vidéo
	char *nom_audio;
	obs_weak_source_t *audio;
	struct analyse *analyse;
	pthread_mutex_t verrou;
	struct analyse_trame *trames; // anneau de NB_TRAMES
	uint64_t derniere;            // indice de la dernière trame écrite (0 = aucune)
	float *mono;
	size_t mono_taille;
	uint64_t ts_son; // horodatage (ns) du dernier échantillon analysé

	// réglages
	bool actif[NB_EFFETS];
	float force[NB_EFFETS];     // intensité de chaque effet (1 = 100 %)
	float frequence[NB_EFFETS]; // effets déclenchés seulement (1 = 100 %)
	bool couleur_auto;
	struct vec4 couleur, couleur_image, couleur_cible; // fixe ; tirée de l'image (fondue) ; dernière mesure
	int decalage_ms;
	float nervosite;   // 0 house … 10 J-core
	float recul_max;   // 0..1 : l'image recule quand les formes prennent l'écran
	float voile;       // 0..1 : 1 = la lumière diffuse de la couche passe toute, plus bas = coupée
	bool coups_larges; // les effets calés sur le kick réagissent aussi à la caisse claire (bass music)
	float dechirure;   // fil : 1 = déchiré, 0 = intact
	struct vec4 scan_bords, led_bords;
	int led_mode; // 0 bas, 1 haut, 2 centre
	bool led_auto;
	struct vec4 led_couleur;

	// état image par image
	struct analyse_trame t;
	uint32_t n_drop, n_kick;
	float age_drop, rot, mosh, temps;
	float onde_l[ANALYSE_ONDE], onde_tex[2 * ANALYSE_ONDE];
	bool onde_init;
	uint32_t hasard;
	uint32_t n_snare;

	// cendres : le vent (dérive en diagonale qui s'emballe avec le son, et des rafales de 2 à 6 s), le feu qui prend
	float vent_x, vent_y, vent_dx, vent_dy, rafale, feu_age;
	float raf_debut, raf_duree, raf_angle, raf_force, raf_prochaine;
	bool raf_active;

	// éclairs
	struct eclair eclairs[NB_ECLAIRS];
	float depuis_eclair, lueur;
	float traces[NB_ECLAIRS][TRACE_N][4]; // une ligne par éclair : x, y, puis un drapeau (nb de branches, sous-branche)
	bool traces_neuves;

	// rayons : 1 sur chaque kick, retombe vite ; rayons_k, rayons_p : les mêmes, mais seulement sur les coups qui
	// lancent un rayon (curseur de fréquence)
	float pouls, rayons_k, rayons_p;

	// fissures : âge (s, -1 = aucune), graine, centre
	struct vec4 fissures[NB_FISSURES];

	// drop à la main (raccourci clavier) : en direct on ne voit pas venir le drop, le DJ peut le donner
	obs_hotkey_id hk_drop;
	bool hk_essaye;
	volatile bool drop_demande;
	uint32_t n_drops; // drops détectés + drops à la main

	// les effets continus (câble, scanner, LED) : leur état ne tire aucun nombre au hasard
	float palier; // le drop relance et TIENT : 1 au drop, tient ~40 s tant que ça envoie, retombe en 3 s au calme
	float cable_ph, tension, bm_l;
	float claques[2][2]; // âge (s, < 0 = aucun), sens
	int claque_k;
	float scan_l[256], *scan; // l'onde du scanner, lissée ; l'historique SCAN_L x SCAN_H pour la texture
	bool scan_init;
	gs_texture_t *t_scan;
	float led_niv, led_hi, led_lo;

	// une scène qu'on réaffiche ne doit pas montrer les traînées de la dernière fois
	float dernier_rendu;
	// OBS peut dessiner la même source plusieurs fois par image (fenêtre Filtres, mode studio, projecteur, multivue) :
	// la couche, qui se nourrit d'elle-même, n'avance qu'une fois, sinon les traînées iraient plus vite à l'écran
	bool couche_faite;

	// limiteur de flashs commun aux éclairs et aux rayons : jamais plus de 3 par seconde
	float depuis_flash;
};

// ---------- son ----------
static void sur_trame(void *param, const struct analyse_trame *t)
{
	struct filtre *f = param; // appelé sous f->verrou, depuis sur_audio
	f->trames[t->indice % NB_TRAMES] = *t;
	f->derniere = t->indice;
}

static void sur_audio(void *param, obs_source_t *source, const struct audio_data *audio, bool muted)
{
	UNUSED_PARAMETER(source);
	UNUSED_PARAMETER(muted); // même coupée dans OBS (retour casque seulement), la musique doit animer les effets
	struct filtre *f = param;
	size_t canaux = audio_output_get_channels(obs_get_audio());
	if (!audio->frames || !canaux)
		return;
	if (f->mono_taille < audio->frames) {
		f->mono = brealloc(f->mono, audio->frames * sizeof(float));
		f->mono_taille = audio->frames;
	}
	for (uint32_t n = 0; n < audio->frames; n++) {
		float s = 0.f;
		size_t c_ok = 0;
		for (size_t c = 0; c < canaux && c < MAX_AV_PLANES; c++)
			if (audio->data[c]) {
				s += ((const float *)audio->data[c])[n];
				c_ok++;
			}
		f->mono[n] = c_ok ? s / (float)c_ok : 0.f;
	}
	struct obs_audio_info oai;
	uint32_t sr = obs_get_audio_info(&oai) ? oai.samples_per_sec : 48000;
	pthread_mutex_lock(&f->verrou);
	analyse_pousser(f->analyse, f->mono, audio->frames);
	f->ts_son = audio->timestamp + (uint64_t)audio->frames * 1000000000ULL / sr;
	pthread_mutex_unlock(&f->verrou);
}

// La source audio est retenue par son nom : si on la renomme, le réglage suit, sinon l'écoute serait perdue au
// prochain démarrage sans un mot.
static void sur_renommage(void *param, calldata_t *cd)
{
	struct filtre *f = param;
	const char *nouveau = calldata_string(cd, "new_name");
	if (!nouveau || !*nouveau)
		return;
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "source_audio", nouveau);
	obs_source_update(f->context, d);
	obs_data_release(d);
}

static void detacher_audio(struct filtre *f)
{
	if (!f->audio)
		return;
	obs_source_t *s = obs_weak_source_get_source(f->audio);
	if (s) {
		signal_handler_disconnect(obs_source_get_signal_handler(s), "rename", sur_renommage, f);
		obs_source_remove_audio_capture_callback(s, sur_audio, f);
		obs_source_release(s);
	}
	obs_weak_source_release(f->audio);
	f->audio = NULL;
}

// La source audio peut apparaître après le filtre (chargement de la collection) : on réessaie à chaque image.
static void attacher_audio(struct filtre *f)
{
	if (f->audio || !f->nom_audio || !*f->nom_audio)
		return;
	obs_source_t *s = obs_get_source_by_name(f->nom_audio);
	if (!s)
		return;
	if (obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO) {
		f->audio = obs_source_get_weak_source(s);
		obs_source_add_audio_capture_callback(s, sur_audio, f);
		signal_handler_connect(obs_source_get_signal_handler(s), "rename", sur_renommage, f);
		obs_log(LOG_INFO, "écoute de la source audio « %s »", f->nom_audio);
	}
	obs_source_release(s);
}

// ---------- réglages ----------
static const char *filtre_nom(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("Filtre");
}

static void filtre_maj(void *data, obs_data_t *settings)
{
	struct filtre *f = data;
	const char *nom = obs_data_get_string(settings, "source_audio");
	if (!f->nom_audio || strcmp(nom, f->nom_audio) != 0) {
		detacher_audio(f);
		bfree(f->nom_audio);
		f->nom_audio = bstrdup(nom);
	}
	for (int e = 0; e < NB_EFFETS; e++) {
		char cle[64];
		f->actif[e] = obs_data_get_bool(settings, CLES[e]);
		snprintf(cle, sizeof(cle), "%s_force", CLES[e]);
		f->force[e] = (float)obs_data_get_int(settings, cle) / 100.f;
		snprintf(cle, sizeof(cle), "%s_freq", CLES[e]);
		f->frequence[e] = a_frequence(e) ? (float)obs_data_get_int(settings, cle) / 100.f : 1.f;
	}
	vec4_from_rgba(&f->couleur, (uint32_t)obs_data_get_int(settings, "couleur"));
	f->couleur_auto = obs_data_get_bool(settings, "couleur_auto");
	f->decalage_ms = (int)obs_data_get_int(settings, "decalage_ms");
	f->nervosite = (float)obs_data_get_int(settings, "nervosite");
	f->recul_max = (float)obs_data_get_int(settings, "recul") / 100.f;
	f->voile = (float)obs_data_get_int(settings, "voile") / 100.f;
	f->coups_larges = obs_data_get_bool(settings, "coups_larges");
	f->dechirure = (float)obs_data_get_int(settings, "dechirure") / 100.f;
	vec4_set(&f->scan_bords, obs_data_get_bool(settings, "scanner_gauche") ? 1.f : 0.f,
		 obs_data_get_bool(settings, "scanner_droite") ? 1.f : 0.f,
		 obs_data_get_bool(settings, "scanner_haut") ? 1.f : 0.f,
		 obs_data_get_bool(settings, "scanner_bas") ? 1.f : 0.f);
	vec4_set(&f->led_bords, obs_data_get_bool(settings, "led_gauche") ? 1.f : 0.f,
		 obs_data_get_bool(settings, "led_droite") ? 1.f : 0.f, 0.f, 0.f);
	f->led_mode = (int)obs_data_get_int(settings, "led_mode");
	f->led_auto = obs_data_get_bool(settings, "led_auto");
	vec4_from_rgba(&f->led_couleur, (uint32_t)obs_data_get_int(settings, "led_couleur"));
}

static void filtre_defauts(obs_data_t *settings)
{
	for (int e = 0; e < NB_EFFETS; e++) {
		char cle[64];
		obs_data_set_default_bool(settings, CLES[e], DEFAUTS[e]);
		snprintf(cle, sizeof(cle), "%s_force", CLES[e]);
		obs_data_set_default_int(settings, cle, 100);
		if (a_frequence(e)) {
			snprintf(cle, sizeof(cle), "%s_freq", CLES[e]);
			obs_data_set_default_int(settings, cle, 100);
		}
	}
	obs_data_set_default_int(settings, "couleur", COULEUR_DEFAUT);
	obs_data_set_default_bool(settings, "couleur_auto", true);
	// mesuré le 31/10 : sans décalage, les effets arrivent ~1 image (17 ms) avant le son entendu (tampon audio d'OBS)
	obs_data_set_default_int(settings, "decalage_ms", 20);
	obs_data_set_default_string(settings, "prereglage", "");
	obs_data_set_default_string(settings, "prereglage_fait", "");
	obs_data_set_default_int(settings, "nervosite", 5);
	obs_data_set_default_int(settings, "recul", 60);
	obs_data_set_default_int(settings, "voile", 100);
	obs_data_set_default_bool(settings, "coups_larges", false);
	obs_data_set_default_int(settings, "dechirure", 100);
	obs_data_set_default_bool(settings, "scanner_gauche", true);
	obs_data_set_default_bool(settings, "scanner_droite", true);
	obs_data_set_default_bool(settings, "scanner_haut", false);
	obs_data_set_default_bool(settings, "scanner_bas", false);
	obs_data_set_default_bool(settings, "led_gauche", true);
	obs_data_set_default_bool(settings, "led_droite", true);
	obs_data_set_default_int(settings, "led_mode", 2);
	obs_data_set_default_bool(settings, "led_auto", true);
	obs_data_set_default_int(settings, "led_couleur", 0xFF1A4AFF); // orange, format OBS 0xAABBGGRR
}

// Les profils perso : les réglages enregistrés par l'utilisateur, communs à tous ses filtres, dans le dossier de
// configuration du plugin. Ni la source audio ni le menu lui-même n'en font partie : un profil décrit un look.
#define PREFIXE_PROFIL "perso:"

static obs_data_t *lire_profils(void)
{
	char *chemin = obs_module_config_path("profils.json");
	obs_data_t *d = chemin ? obs_data_create_from_json_file_safe(chemin, "bak") : NULL;
	bfree(chemin);
	return d ? d : obs_data_create();
}

static void ecrire_profils(obs_data_t *d)
{
	char *dossier = obs_module_config_path("");
	char *chemin = obs_module_config_path("profils.json");
	if (dossier && chemin) {
		os_mkdirs(dossier);
		if (!obs_data_save_json_safe(d, chemin, "tmp", "bak"))
			obs_log(LOG_WARNING, "impossible d'enregistrer les profils : %s", chemin);
	}
	bfree(dossier);
	bfree(chemin);
}

static bool reglage_hors_profil(const char *nom)
{
	return strcmp(nom, "source_audio") == 0 || strcmp(nom, "prereglage") == 0 ||
	       strcmp(nom, "prereglage_fait") == 0 || strcmp(nom, "profil_nom") == 0;
}

static void copier_reglages(obs_data_t *de, obs_data_t *vers)
{
	for (obs_data_item_t *it = obs_data_first(de); it; obs_data_item_next(&it)) {
		const char *nom = obs_data_item_get_name(it);
		if (reglage_hors_profil(nom))
			continue;
		switch (obs_data_item_gettype(it)) {
		case OBS_DATA_BOOLEAN:
			obs_data_set_bool(vers, nom, obs_data_item_get_bool(it));
			break;
		case OBS_DATA_NUMBER:
			if (obs_data_item_numtype(it) == OBS_DATA_NUM_INT)
				obs_data_set_int(vers, nom, obs_data_item_get_int(it));
			else
				obs_data_set_double(vers, nom, obs_data_item_get_double(it));
			break;
		case OBS_DATA_STRING:
			obs_data_set_string(vers, nom, obs_data_item_get_string(it));
			break;
		default:
			break;
		}
	}
}

// Rend le profil demandé (à libérer), ou NULL s'il n'existe pas.
static obs_data_t *trouver_profil(obs_data_array_t *tab, const char *nom, size_t *position)
{
	size_t n = obs_data_array_count(tab);
	for (size_t k = 0; k < n; k++) {
		obs_data_t *p = obs_data_array_item(tab, k);
		if (strcmp(obs_data_get_string(p, "nom"), nom) == 0) {
			if (position)
				*position = k;
			return p;
		}
		obs_data_release(p);
	}
	return NULL;
}

static obs_data_array_t *tableau_profils(obs_data_t *d)
{
	obs_data_array_t *tab = obs_data_get_array(d, "profils");
	return tab ? tab : obs_data_array_create();
}

static bool appliquer_profil(const char *nom, obs_data_t *settings)
{
	obs_data_t *d = lire_profils();
	obs_data_array_t *tab = tableau_profils(d);
	obs_data_t *p = trouver_profil(tab, nom, NULL);
	if (p) {
		obs_data_t *r = obs_data_get_obj(p, "reglages");
		if (r) {
			copier_reglages(r, settings);
			obs_data_release(r);
		}
		obs_data_release(p);
	}
	obs_data_array_release(tab);
	obs_data_release(d);
	return p != NULL;
}

static void remplir_prereglages(obs_property_t *pre)
{
	obs_property_list_clear(pre);
	obs_property_list_add_string(pre, obs_module_text("Prereglage.Perso"), "");
	char cle[64];
	for (size_t k = 0; k < NB_PREREGLAGES; k++) {
		snprintf(cle, sizeof(cle), "Prereglage.%s", PREREGLAGES[k].cle);
		obs_property_list_add_string(pre, obs_module_text(cle), PREREGLAGES[k].cle);
	}
	obs_data_t *d = lire_profils();
	obs_data_array_t *tab = tableau_profils(d);
	size_t n = obs_data_array_count(tab);
	for (size_t k = 0; k < n; k++) {
		obs_data_t *p = obs_data_array_item(tab, k);
		const char *nom = obs_data_get_string(p, "nom");
		struct dstr val = {0};
		dstr_printf(&val, PREFIXE_PROFIL "%s", nom);
		obs_property_list_add_string(pre, nom, val.array);
		dstr_free(&val);
		obs_data_release(p);
	}
	obs_data_array_release(tab);
	obs_data_release(d);
}

// OBS rappelle cette fonction à chaque ouverture des propriétés, pas seulement quand le menu change. On retient donc ce
// qui a déjà été appliqué : sinon, rouvrir la fenêtre écraserait tout ce qui a été retouché depuis.
static bool prereglage_choisi(obs_properties_t *props, obs_property_t *p, obs_data_t *settings)
{
	UNUSED_PARAMETER(p);
	const char *cle = obs_data_get_string(settings, "prereglage");
	if (strcmp(cle, obs_data_get_string(settings, "prereglage_fait")) == 0)
		return false;
	bool applique = false;
	if (strncmp(cle, PREFIXE_PROFIL, strlen(PREFIXE_PROFIL)) == 0) {
		applique = appliquer_profil(cle + strlen(PREFIXE_PROFIL), settings);
	} else {
		for (size_t k = 0; k < NB_PREREGLAGES; k++)
			if (strcmp(cle, PREREGLAGES[k].cle) == 0) {
				const struct prereglage *pr = &PREREGLAGES[k];
				for (int e = 0; e < NB_EFFETS; e++) {
					char c[64];
					obs_data_set_bool(settings, CLES[e], pr->effets[e]);
					snprintf(c, sizeof(c), "%s_force", CLES[e]);
					obs_data_set_int(settings, c, 100);
					if (a_frequence(e)) {
						snprintf(c, sizeof(c), "%s_freq", CLES[e]);
						obs_data_set_int(settings, c, 100);
					}
				}
				obs_data_set_int(settings, "nervosite", pr->nervosite);
				obs_data_set_int(settings, "recul", pr->recul);
				obs_data_set_int(settings, "voile", pr->voile);
				obs_data_set_bool(settings, "coups_larges", pr->coups_larges);
				applique = true;
				break;
			}
	}
	// Ne pas remettre "prereglage" à "" : modifier la propriété qui a déclenché ce rappel le relancerait avec une clé
	// vide, et l'interface ne se rafraîchirait plus. Le genre reste affiché, on voit lequel est actif.
	obs_data_set_string(settings, "prereglage_fait", cle);
	if (applique) {
		// OBS a déjà prévenu le filtre avant d'appeler cette fonction, avec les anciennes valeurs. Sans ça, les cases
		// changent à l'écran mais les effets ne suivent qu'à la modification suivante.
		struct filtre *f = obs_properties_get_param(props);
		if (f)
			filtre_maj(f, settings);
	}
	return applique;
}

static bool profil_enregistrer(obs_properties_t *props, obs_property_t *bouton, void *data)
{
	UNUSED_PARAMETER(bouton);
	struct filtre *f = data;
	obs_data_t *settings = obs_source_get_settings(f->context);
	const char *nom = obs_data_get_string(settings, "profil_nom");
	if (!*nom) {
		obs_data_release(settings);
		return false;
	}
	obs_data_t *d = lire_profils();
	obs_data_array_t *tab = tableau_profils(d);
	size_t position = 0;
	obs_data_t *existant = trouver_profil(tab, nom, &position);
	if (existant) { // même nom : on remplace
		obs_data_array_erase(tab, position);
		obs_data_release(existant);
	}
	obs_data_t *profil = obs_data_create();
	obs_data_t *r = obs_data_create();
	copier_reglages(settings, r);
	obs_data_set_string(profil, "nom", nom);
	obs_data_set_obj(profil, "reglages", r);
	obs_data_array_push_back(tab, profil);
	obs_data_set_array(d, "profils", tab);
	ecrire_profils(d);
	obs_data_release(r);
	obs_data_release(profil);
	obs_data_array_release(tab);
	obs_data_release(d);

	struct dstr val = {0};
	dstr_printf(&val, PREFIXE_PROFIL "%s", nom);
	remplir_prereglages(obs_properties_get(props, "prereglage"));
	obs_data_set_string(settings, "prereglage_fait", val.array); // déjà en place : rien à réappliquer
	obs_data_set_string(settings, "prereglage", val.array);
	obs_data_set_string(settings, "profil_nom", "");
	dstr_free(&val);
	obs_data_release(settings);
	return true;
}

static bool profil_supprimer(obs_properties_t *props, obs_property_t *bouton, void *data)
{
	UNUSED_PARAMETER(bouton);
	struct filtre *f = data;
	obs_data_t *settings = obs_source_get_settings(f->context);
	const char *cle = obs_data_get_string(settings, "prereglage");
	if (strncmp(cle, PREFIXE_PROFIL, strlen(PREFIXE_PROFIL)) != 0) {
		obs_data_release(settings);
		return false;
	}
	obs_data_t *d = lire_profils();
	obs_data_array_t *tab = tableau_profils(d);
	size_t position = 0;
	obs_data_t *existant = trouver_profil(tab, cle + strlen(PREFIXE_PROFIL), &position);
	if (existant) {
		obs_data_array_erase(tab, position);
		obs_data_release(existant);
		obs_data_set_array(d, "profils", tab);
		ecrire_profils(d);
	}
	obs_data_array_release(tab);
	obs_data_release(d);
	remplir_prereglages(obs_properties_get(props, "prereglage"));
	obs_data_set_string(settings, "prereglage_fait", ""); // les réglages en cours ne bougent pas
	obs_data_set_string(settings, "prereglage", "");
	obs_data_release(settings);
	return true;
}

static bool ajoute_source_audio(void *param, obs_source_t *source)
{
	obs_property_t *liste = param;
	if (obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) {
		const char *nom = obs_source_get_name(source);
		obs_property_list_add_string(liste, nom, nom);
	}
	return true;
}

// Sans source audio, le filtre ne reçoit aucun son : aucun effet ne se déclenche et rien ne l'explique.
// C'est le piège du premier lancement.
// On affiche donc l'état réel en haut des propriétés.
static bool source_audio_choisie(obs_properties_t *props, obs_property_t *p, obs_data_t *settings)
{
	UNUSED_PARAMETER(p);
	obs_property_t *info = obs_properties_get(props, "etat_audio");
	if (!info)
		return false;
	const char *nom = obs_data_get_string(settings, "source_audio");
	if (!nom || !*nom) {
		obs_property_set_description(info, obs_module_text("EtatAudio.Aucune"));
	} else {
		// l'état réel : la source choisie existe-t-elle encore, et a-t-elle du son ?
		obs_source_t *s = obs_get_source_by_name(nom);
		bool trouvee = s && (obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO);
		obs_source_release(s);
		char texte[320];
		snprintf(texte, sizeof(texte), obs_module_text(trouvee ? "EtatAudio.Ecoute" : "EtatAudio.Introuvable"),
			 nom);
		obs_property_set_description(info, texte);
	}
	return true;
}

// Les réglages d'un effet. C'est la fenêtre en arbre (panneau-effets.cpp) qui les affiche : les propriétés d'OBS n'ont pas
// de liste repliable.
obs_properties_t *fracas_bloc_effet(int e)
{
	char cle[64];
	obs_properties_t *bloc = obs_properties_create();
	char nom[64];
	snprintf(nom, sizeof(nom), "%s_force", CLES[e]);
	obs_property_t *fo = obs_properties_add_int_slider(bloc, nom, obs_module_text("Intensite"), 0, 150, 5);
	obs_property_int_set_suffix(fo, " %");
	obs_property_set_long_description(fo, obs_module_text("Intensite.Aide"));
	if (a_frequence(e)) {
		snprintf(nom, sizeof(nom), "%s_freq", CLES[e]);
		obs_property_t *fq = obs_properties_add_int_slider(bloc, nom, obs_module_text("Frequence"), 0, 200, 10);
		obs_property_int_set_suffix(fq, " %");
		snprintf(cle, sizeof(cle), "Frequence.%s", CLES[e]);
		obs_property_set_long_description(fq, obs_module_text(cle));
	}
	if (e == E_FIL) {
		obs_property_t *de =
			obs_properties_add_int_slider(bloc, "dechirure", obs_module_text("Dechirure"), 0, 100, 10);
		obs_property_int_set_suffix(de, " %");
		obs_property_set_long_description(de, obs_module_text("Dechirure.Aide"));
	} else if (e == E_SCANNER) {
		obs_properties_add_bool(bloc, "scanner_gauche", obs_module_text("Bord.gauche"));
		obs_properties_add_bool(bloc, "scanner_droite", obs_module_text("Bord.droite"));
		obs_properties_add_bool(bloc, "scanner_haut", obs_module_text("Bord.haut"));
		obs_properties_add_bool(bloc, "scanner_bas", obs_module_text("Bord.bas"));
	} else if (e == E_LED) {
		obs_property_t *mo = obs_properties_add_list(bloc, "led_mode", obs_module_text("Led.Mode"),
							     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
		obs_property_list_add_int(mo, obs_module_text("Led.Mode.centre"), 2);
		obs_property_list_add_int(mo, obs_module_text("Led.Mode.bas"), 0);
		obs_property_list_add_int(mo, obs_module_text("Led.Mode.haut"), 1);
		obs_properties_add_bool(bloc, "led_gauche", obs_module_text("Bord.gauche"));
		obs_properties_add_bool(bloc, "led_droite", obs_module_text("Bord.droite"));
		obs_properties_add_bool(bloc, "led_auto", obs_module_text("CouleurAuto"));
		obs_properties_add_color(bloc, "led_couleur", obs_module_text("Led.Couleur"));
	}
	return bloc;
}

int fracas_nb_effets(void)
{
	return NB_EFFETS;
}

const char *fracas_cle_effet(int e)
{
	return CLES[e];
}

static bool effets_ouvrir(obs_properties_t *props, obs_property_t *bouton, void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(bouton);
	struct filtre *f = data;
	if (f)
		fracas_panneau_ouvrir(f->context);
	return false;
}

static obs_properties_t *filtre_proprietes(void *data)
{
	obs_properties_t *props = obs_properties_create();
	obs_properties_set_param(props, data, NULL);
	// Description définie par source_audio_choisie(), que OBS appelle à l'ouverture de la fenêtre.
	obs_properties_add_text(props, "etat_audio", obs_module_text("EtatAudio.Aucune"), OBS_TEXT_INFO);
	obs_property_t *liste = obs_properties_add_list(props, "source_audio", obs_module_text("SourceAudio"),
							OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(liste, obs_module_text("Aucune"), "");
	obs_enum_sources(ajoute_source_audio, liste);
	obs_property_set_long_description(liste, obs_module_text("SourceAudio.Aide"));
	obs_property_set_modified_callback(liste, source_audio_choisie);
	obs_property_t *pre = obs_properties_add_list(props, "prereglage", obs_module_text("Prereglage"),
						      OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	remplir_prereglages(pre);
	obs_property_set_long_description(pre, obs_module_text("Prereglage.Aide"));
	obs_property_set_modified_callback(pre, prereglage_choisi);
	obs_property_t *nom_profil =
		obs_properties_add_text(props, "profil_nom", obs_module_text("Profil.Nom"), OBS_TEXT_DEFAULT);
	obs_property_set_long_description(nom_profil, obs_module_text("Profil.Aide"));
	obs_properties_add_button2(props, "profil_enregistrer", obs_module_text("Profil.Enregistrer"),
				   profil_enregistrer, data);
	obs_properties_add_button2(props, "profil_supprimer", obs_module_text("Profil.Supprimer"), profil_supprimer,
				   data);
	struct filtre *fi = data;
	char *texte_liste = fi ? fracas_panneau_texte_bouton(fi->context) : bstrdup(obs_module_text("Effets.Ouvrir"));
	obs_properties_add_button2(props, "effets_ouvrir", texte_liste, effets_ouvrir, data);
	bfree(texte_liste);
	obs_property_t *cl = obs_properties_add_bool(props, "coups_larges", obs_module_text("CoupsLarges"));
	obs_property_set_long_description(cl, obs_module_text("CoupsLarges.Aide"));
	obs_property_t *ca = obs_properties_add_bool(props, "couleur_auto", obs_module_text("CouleurAuto"));
	obs_property_set_long_description(ca, obs_module_text("CouleurAuto.Aide"));
	obs_properties_add_color(props, "couleur", obs_module_text("Couleur"));
	obs_property_t *dec =
		obs_properties_add_int_slider(props, "decalage_ms", obs_module_text("Decalage"), -500, 1000, 10);
	obs_property_int_set_suffix(dec, " ms");
	obs_property_set_long_description(dec, obs_module_text("Decalage.Aide"));
	obs_property_t *nv = obs_properties_add_int_slider(props, "nervosite", obs_module_text("Nervosite"), 0, 10, 1);
	obs_property_set_long_description(nv, obs_module_text("Nervosite.Aide"));
	obs_property_t *re = obs_properties_add_int_slider(props, "recul", obs_module_text("Recul"), 0, 100, 5);
	obs_property_int_set_suffix(re, " %");
	obs_property_set_long_description(re, obs_module_text("Recul.Aide"));
	obs_property_t *vo = obs_properties_add_int_slider(props, "voile", obs_module_text("Voile"), 0, 100, 5);
	obs_property_int_set_suffix(vo, " %");
	obs_property_set_long_description(vo, obs_module_text("Voile.Aide"));
	// Le même avertissement que dans les README, visible aussi dans l'interface.
	obs_properties_add_text(props, "avert_flashs", obs_module_text("Avertissement.Flashs"), OBS_TEXT_INFO);
	return props;
}

// ---------- vie du filtre ----------
static void filtre_detruire(void *data)
{
	struct filtre *f = data;
	if (f->hk_drop != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(f->hk_drop);
	detacher_audio(f);
	obs_enter_graphics();
	gs_effect_destroy(f->e_couche);
	gs_effect_destroy(f->e_impact);
	gs_texture_destroy(f->t_onde);
	gs_texture_destroy(f->t_scan);
	gs_texture_destroy(f->t_eclairs);
	gs_texrender_destroy(f->entree);
	gs_texrender_destroy(f->couches[0]);
	gs_texrender_destroy(f->couches[1]);
	gs_texrender_destroy(f->petit);
	gs_stagesurface_destroy(f->lecture);
	obs_leave_graphics();
	analyse_detruire(f->analyse);
	pthread_mutex_destroy(&f->verrou);
	bfree(f->trames);
	bfree(f->scan);
	bfree(f->mono);
	bfree(f->nom_audio);
	bfree(f);
}

static gs_effect_t *charge_effet(const char *nom)
{
	char *chemin = obs_module_file(nom);
	gs_effect_t *e = gs_effect_create_from_file(chemin, NULL);
	if (!e)
		obs_log(LOG_ERROR, "%s introuvable ou invalide", nom);
	bfree(chemin);
	return e;
}

static void sur_raccourci_drop(void *data, obs_hotkey_id id, obs_hotkey_t *key, bool appuye)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(key);
	struct filtre *f = data;
	if (appuye)
		os_atomic_set_bool(&f->drop_demande, true);
}

static void *filtre_creer(obs_data_t *settings, obs_source_t *context)
{
	struct filtre *f = bzalloc(sizeof(*f));
	f->context = context;
	f->hk_drop = OBS_INVALID_HOTKEY_ID;
	for (int k = 0; k < NB_FISSURES; k++)
		vec4_set(&f->fissures[k], -1.f, 0.f, 0.f, 0.f);
	pthread_mutex_init(&f->verrou, NULL);
	f->trames = bzalloc(NB_TRAMES * sizeof(struct analyse_trame));
	f->scan = bzalloc(SCAN_L * SCAN_H * sizeof(float));
	f->claques[0][0] = f->claques[1][0] = -1.f;
	f->claques[1][1] = 1.f;
	f->led_hi = .5f;
	f->led_lo = .2f;
	struct obs_audio_info oai;
	f->analyse = analyse_creer(obs_get_audio_info(&oai) ? oai.samples_per_sec : 48000, sur_trame, f);

	obs_enter_graphics();
	f->e_couche = charge_effet("effets/couche.effect");
	f->e_impact = charge_effet("effets/impact.effect");
	f->t_onde = gs_texture_create(ANALYSE_ONDE, 2, GS_R32F, 1, NULL, GS_DYNAMIC);
	f->t_scan = gs_texture_create(SCAN_L, SCAN_H, GS_R32F, 1, NULL, GS_DYNAMIC);
	f->t_eclairs = gs_texture_create(TRACE_N, NB_ECLAIRS, GS_RGBA32F, 1, NULL, GS_DYNAMIC);
	f->entree = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	f->couches[0] = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE); // flottante : la brûlure accumule au-delà de 1
	f->couches[1] = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	f->petit = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	f->lecture = gs_stagesurface_create(PETIT_L, PETIT_H, GS_RGBA);
	obs_leave_graphics();
	if (!f->e_couche || !f->e_impact || !f->t_onde || !f->t_scan || !f->t_eclairs) {
		filtre_detruire(f);
		return NULL;
	}
	vec4_set(&f->couleur_image, 1.f, .72f, .45f, 1.f);
	f->couleur_cible = f->couleur_image;
	filtre_maj(f, settings);
	return f;
}

static float lisse01(float a, float b, float x)
{
	float t = (x - a) / (b - a);
	t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
	return t * t * (3.f - 2.f * t);
}

// valeur de l'onde en u (0..1), interpolée comme la texture de la référence
static float onde_en(const float *o, float u)
{
	float x = (u < 0.f ? 0.f : (u > 1.f ? 1.f : u)) * ANALYSE_ONDE - .5f;
	if (x <= 0.f)
		return o[0];
	if (x >= ANALYSE_ONDE - 1)
		return o[ANALYSE_ONDE - 1];
	int i = (int)x;
	float fr = x - (float)i;
	return o[i] + (o[i + 1] - o[i]) * fr;
}

// ondeL de la référence, calculée une fois par image sur le processeur (au lieu de 16 lectures par pixel)
static void lisse_onde(const float *o, float w, float reac, float gain, float *sortie)
{
	for (int k = 0; k < ANALYSE_ONDE; k++) {
		float u = ((float)k + .5f) / ANALYSE_ONDE;
		float v2 = 0.f;
		for (int j = -2; j <= 2; j++)
			v2 += onde_en(o, u + (float)j * w);
		v2 *= .2f;
		float v = v2;
		if (reac >= .01f) {
			float s = 0.f, n = 0.f;
			for (int j = -5; j <= 5; j++) {
				float g = 6.f - fabsf((float)j);
				s += onde_en(o, u + (float)j * .4f * w) * g;
				n += g;
			}
			v = v2 + (s / n - v2) * reac;
		}
		sortie[k] = v * gain;
	}
}

// La couleur de la lumière de l'image (bougie, lune, lave…), poussée pour qu'elle se lise ; une image grise donne
// un blanc froid teinté, une lumière rouge donne du blanc incandescent (le rouge reste l'événement des drops).
// Même règle que couleur_image() du rendu du set (reference/render.py).
static void couleur_dominante(const uint8_t *px, uint32_t pas_ligne, struct vec4 *sortie)
{
	enum { N = PETIT_L * PETIT_H };
	static float score[N];
	float tri[N];
	for (int y = 0; y < PETIT_H; y++)
		for (int x = 0; x < PETIT_L; x++) {
			const uint8_t *p = px + y * pas_ligne + x * 4;
			float r = p[0] / 255.f, g = p[1] / 255.f, b = p[2] / 255.f;
			float lum = .299f * r + .587f * g + .114f * b;
			float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b));
			score[y * PETIT_L + x] = tri[y * PETIT_L + x] =
				lum * (.25f + mx - mn); // une petite flamme vive l'emporte sur une grande brume
		}
	// seuil du 1 % le plus lumineux (sélection partielle, assez rapide pour 2304 points)
	int k = N - N / 100 - 1;
	int lo = 0, hi = N - 1;
	while (lo < hi) {
		float piv = tri[(lo + hi) / 2];
		int i = lo, j = hi;
		while (i <= j) {
			while (tri[i] < piv)
				i++;
			while (tri[j] > piv)
				j--;
			if (i <= j) {
				float t = tri[i];
				tri[i++] = tri[j];
				tri[j--] = t;
			}
		}
		if (k <= j)
			hi = j;
		else if (k >= i)
			lo = i;
		else
			break;
	}
	float seuil = tri[k], c[3] = {0, 0, 0};
	int n = 0;
	for (int y = 0; y < PETIT_H; y++)
		for (int x = 0; x < PETIT_L; x++)
			if (score[y * PETIT_L + x] >= seuil) {
				const uint8_t *p = px + y * pas_ligne + x * 4;
				for (int j = 0; j < 3; j++)
					c[j] += p[j] / 255.f;
				n++;
			}
	if (!n)
		return;
	float mx = 1e-4f;
	for (int j = 0; j < 3; j++)
		mx = fmaxf(mx, c[j] / n);
	for (int j = 0; j < 3; j++)
		c[j] = c[j] / n / (mx + 1e-4f);
	float sat = 1.f - fminf(c[0], fminf(c[1], c[2]));
	if (sat < .55f)
		for (int j = 0; j < 3; j++)
			c[j] = 1.f - (1.f - c[j]) * fminf(1.6f, .55f / fmaxf(sat, 1e-3f));
	if (c[1] < .45f && c[2] < .45f) { // lumière rouge : les formes passent au blanc incandescent
		c[0] = 1.f;
		c[1] = .72f;
		c[2] = .45f;
	}
	for (int j = 0; j < 3; j++)
		c[j] = (.8f * fminf(1.f, fmaxf(0.f, c[j])) + .2f) * .95f;
	vec4_set(sortie, c[0], c[1], c[2], 1.f);
}

static float aleatoire(struct filtre *f) // 0..1, xorshift
{
	uint32_t x = f->hasard ? f->hasard : 0x9E3779B9u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	f->hasard = x;
	return (float)(x >> 8) / 16777216.f;
}

// --- forme des éclairs : les mêmes formules que le shader (hash, bruit, point_trait), en C ---
static float fr(float x)
{
	return x - floorf(x);
}

static float hash2(float x, float y)
{
	x = fr(x * 123.34f);
	y = fr(y * 456.21f);
	float d = x * (x + 45.32f) + y * (y + 45.32f);
	return fr((x + d) * (y + d));
}

static float vn1(float x)
{
	float i = floorf(x), t = x - i;
	float a = hash2(i, 3.f), b = hash2(i + 1.f, 3.f);
	return a + (b - a) * (t * t * (3.f - 2.f * t));
}

// point à la fraction t du trait a → a+ab, déporté par un bruit en zigzag (nul au départ)
static void point_trait(float ax, float ay, float abx, float aby, float g, float t, float amp, float *o)
{
	float L = sqrtf(abx * abx + aby * aby);
	float nx = -aby / L, ny = abx / L;
	float dv = (vn1(t * 4.f + g) - .5f) * .36f + (vn1(t * 11.f + g * 2.f) - .5f) * .2f +
		   (vn1(t * 29.f + g * 3.f) - .5f) * .1f + (hash2(floorf(t * 48.f), g) - .5f) * .05f;
	float u = fminf(fmaxf(t / .12f, 0.f), 1.f);
	float k = dv * fminf(L, .6f) * amp * (u * u * (3.f - 2.f * u));
	o[0] = ax + abx * t + nx * k;
	o[1] = ay + aby * t + ny * k;
}

static void tourne2(float x, float y, float a, float *o)
{
	float c = cosf(a), s = sinf(a);
	o[0] = c * x - s * y;
	o[1] = s * x + c * y;
}

// suite de n+1 points du trait a → a+ab, rangée dans T à partir de l'indice 0
static void trace_trait(float (*T)[4], float ax, float ay, float abx, float aby, float g, int n, float amp)
{
	T[0][0] = ax;
	T[0][1] = ay;
	for (int i = 1; i <= n; i++)
		point_trait(ax, ay, abx, aby, g, (float)i / (float)n, amp, T[i]);
}

static void trace_eclair(struct filtre *f, int k)
{
	const struct eclair *e = &f->eclairs[k];
	float(*T)[4] = f->traces[k];
	memset(T, 0, sizeof(f->traces[k]));
	float abx = e->bx - e->ax, aby = e->by - e->ay, g = e->graine;
	trace_trait(T, e->ax, e->ay, abx, aby, g, TRACE_TRONC - 1, 1.f); // le tronc
	float nb = 2.f + floorf(hash2(g, 9.f) * 3.f);                     // 2 à 4 branches
	T[0][2] = nb;
	for (int r = 0; r < 4 && (float)r < nb; r++) {
		float (*B)[4] = T + TRACE_TRONC + r * TRACE_BRANCHE;
		float gr = g + 7.3f * (float)(r + 1);
		float t0 = .1f + .75f * hash2(gr, .5f);
		float o[2], v[2], o2[2], v2[2];
		point_trait(e->ax, e->ay, abx, aby, g, t0, 1.f, o);
		float an = (hash2(gr, 1.f) > .5f ? 1.f : -1.f) * (.35f + .6f * hash2(gr, 2.f));
		tourne2(abx, aby, an, v);
		float lg = (.2f + .35f * hash2(gr, 4.f)) * (1.f - .4f * t0);
		v[0] *= lg;
		v[1] *= lg;
		trace_trait(B, o[0], o[1], v[0], v[1], gr, 20, .8f);
		float t1 = .3f + .4f * hash2(gr, 5.f);
		point_trait(o[0], o[1], v[0], v[1], gr, t1, .8f, o2);
		if (hash2(gr, 6.f) > .5f) { // une branche sur deux a sa sous-branche
			B[0][2] = 1.f;
			tourne2(v[0], v[1], -an * .8f, v2);
			trace_trait(B + 21, o2[0], o2[1], v2[0] * .6f, v2[1] * .6f, gr + 3.1f, 12, .7f);
		}
	}
	f->traces_neuves = true;
}

// la base à 0-130 px d'un bord, puis vers l'intérieur avec un angle au hasard, en traversant
// entre 8 et 85 % de l'image, et jamais plus court que la moitié de la hauteur de l'écran (banque d'effets)
static void lance_eclair(struct filtre *f, float force, float asp)
{
	int libre = 0;
	for (int k = 0; k < NB_ECLAIRS; k++)
		if (f->eclairs[k].force <= 0.f || f->eclairs[k].age > f->eclairs[libre].age)
			libre = k;
	for (int k = 0; k < NB_ECLAIRS; k++)
		if (f->eclairs[k].force <= 0.f) {
			libre = k;
			break;
		}
	struct eclair *e = &f->eclairs[libre];
	float tot = 2.f + 2.f * asp, r = aleatoire(f) * tot;
	int bord = r < 1.f ? 0 : (r < 2.f ? 1 : (r < 2.f + asp ? 2 : 3)); // gauche, droite, haut, bas
	float prof = aleatoire(f) * 130.f / 1080.f, normale;
	if (bord < 2) {
		e->ax = (-asp / 2.f + prof) * (bord == 0 ? 1.f : -1.f);
		e->ay = aleatoire(f) - .5f;
		normale = bord == 0 ? 0.f : 3.14159265f;
	} else {
		e->ax = (aleatoire(f) - .5f) * asp;
		e->ay = (.5f - prof) * (bord == 2 ? 1.f : -1.f);
		normale = bord == 2 ? -1.5707963f : 1.5707963f;
	}
	// on retire l'angle tant qu'il ne laisse pas assez de place devant l'éclair
	float an = normale, place = 0.f;
	for (int essai = 0; essai < 30; essai++) {
		an = normale + (aleatoire(f) - .5f) * 2.3f;
		float dx = cosf(an), dy = sinf(an);
		float tx = fabsf(dx) > 1e-6f ? ((dx > 0.f ? asp / 2.f : -asp / 2.f) - e->ax) / dx : 1e9f;
		float ty = fabsf(dy) > 1e-6f ? ((dy > 0.f ? .5f : -.5f) - e->ay) / dy : 1e9f;
		place = fminf(tx, ty);
		if (place >= ECLAIR_LONG_MIN / .85f)
			break;
	}
	float L = fmaxf(ECLAIR_LONG_MIN, place * (.08f + .77f * sqrtf(aleatoire(f))));
	e->bx = e->ax + cosf(an) * L;
	e->by = e->ay + sinf(an) * L;
	e->age = 0.f;
	e->graine = aleatoire(f) * 100.f;
	e->force = force;
	trace_eclair(f, libre);
	f->depuis_eclair = 0.f;
#ifdef FRACAS_TRACES
	obs_log(LOG_INFO, "éclair force %.2f de (%.2f, %.2f) à (%.2f, %.2f)", force, e->ax, e->ay, e->bx, e->by);
#endif
}

// fissures : le drop casse la vitre ; de gros kicks dans les 8 s qui suivent ajoutent jusqu'à 2 impacts
static void tick_fissures(struct filtre *f, float secondes, bool drop, bool coup, float act, float asp)
{
	float dernier = 99.f;
	int vivants = 0;
	for (int k = 0; k < NB_FISSURES; k++)
		if (f->fissures[k].x >= 0.f) {
			f->fissures[k].x += secondes;
			dernier = fminf(dernier, f->fissures[k].x);
			vivants += f->fissures[k].x < 8.f;
		}
	float fq = f->frequence[E_FISSURES];
	if (!f->actif[E_FISSURES] || fq <= 0.f)
		return;
	if (!drop && !(coup && act > .8f && dernier > .6f && dernier < 8.f && vivants < 3 && aleatoire(f) < .35f * fq))
		return;
	int k = 0;
	if (drop) {
		for (int j = 0; j < NB_FISSURES; j++)
			vec4_set(&f->fissures[j], -1.f, 0.f, 0.f, 0.f);
	} else {
		float pire = -1.f; // la plus vieille, ou une place libre
		for (int j = 0; j < NB_FISSURES; j++) {
			float age = f->fissures[j].x >= 0.f ? f->fissures[j].x : 99.f;
			if (age > pire) {
				pire = age;
				k = j;
			}
		}
	}
	float g = aleatoire(f) * 100.f;
	float cx = (aleatoire(f) - .5f) * asp * .75f;
	vec4_set(&f->fissures[k], 0.f, g, cx, (aleatoire(f) - .5f) * .7f);
}

static void filtre_tick(void *data, float secondes)
{
	struct filtre *f = data;
	attacher_audio(f);
	f->temps += secondes;
	f->couche_faite = false;
	f->depuis_flash += secondes;
	// OBS charge les filtres comme sources privées, qui ne peuvent pas avoir de raccourci : on l'accroche à la source
	// qui porte le filtre (il apparaît sous son nom dans Paramètres > Raccourcis et se sauvegarde avec elle)
	obs_source_t *parent = obs_filter_get_parent(f->context);
	if (f->hk_drop == OBS_INVALID_HOTKEY_ID && !f->hk_essaye && parent) {
		f->hk_essaye = true;
		f->hk_drop = obs_hotkey_register_source(parent, "fracas.drop", obs_module_text("Raccourci.Drop"),
							sur_raccourci_drop, f);
		if (f->hk_drop == OBS_INVALID_HOTKEY_ID)
			obs_log(LOG_WARNING, "raccourci « drop » refusé par OBS (source « %s »)",
				obs_source_get_name(parent));
	}

	// la trame d'analyse à afficher, en tenant compte du décalage audio réglé
	pthread_mutex_lock(&f->verrou);
	if (f->derniere) {
		int64_t recul = (int64_t)roundf((float)f->decalage_ms * ANALYSE_FPS / 1000.f);
		if (recul < 0)
			recul = 0;
		if (recul > NB_TRAMES - 2)
			recul = NB_TRAMES - 2;
		uint64_t i = f->derniere > (uint64_t)recul ? f->derniere - (uint64_t)recul : 1;
		f->t = f->trames[i % NB_TRAMES];
	}
	pthread_mutex_unlock(&f->verrou);

	// la couleur de l'image glisse vers la dernière mesure en ~1 s (fondu entre deux plans)
	float g = fminf(1.f, secondes / 1.f);
	vec4_set(&f->couleur_image, f->couleur_image.x + (f->couleur_cible.x - f->couleur_image.x) * g,
		 f->couleur_image.y + (f->couleur_cible.y - f->couleur_image.y) * g,
		 f->couleur_image.z + (f->couleur_cible.z - f->couleur_image.z) * g, 1.f);

	// bass music : la basse couvre le kick, certains passages n'ont presque aucun coup détecté alors que la caisse
	// claire est bien là (ECLION, 04/11) ; en l'additionnant au compteur, tout ce qui suit le kick réagit aux deux
	if (f->coups_larges) {
		f->t.kick = fmaxf(f->t.kick, f->t.snare);
		f->t.n_kick += f->t.n_snare;
	}
	const struct analyse_trame *t = &f->t;
	float act = t->act, reac = lisse01(.25f, .85f, act);
	bool drop = false;
	bool a_la_main = os_atomic_exchange_bool(&f->drop_demande, false);
	// l'éclat du drop retombe en 3 s (violence.py) ; un drop à la main pas plus d'une fois par seconde (flashs)
	if (t->n_drop != f->n_drop || (a_la_main && (!f->n_drops || f->age_drop > 1.f))) {
		f->n_drop = t->n_drop;
		f->n_drops++;
		f->age_drop = 0.f;
		drop = true;
	} else {
		f->age_drop += secondes;
	}
	bool coup = t->n_kick != f->n_kick, caisse = t->n_snare != f->n_snare;
	f->n_kick = t->n_kick;
	f->n_snare = t->n_snare;

	// vent des cendres (violence.py, preparer_vent, en version direct)
	{
		float n = hypotf(.55f, 1.f), v = .06f + .05f * (.1f + 1.2f * act + 2.f * t->kick * act);
		float vx = .55f / n * v, vy = 1.f / n * v;
		if (f->raf_prochaine <= 0.f)
			f->raf_prochaine = f->temps + 8.f + 17.f * aleatoire(f);
		if (!f->raf_active && f->temps >= f->raf_prochaine) {
			f->raf_active = true;
			f->raf_debut = f->temps;
			f->raf_duree = 2.5f + 3.5f * aleatoire(f);
			f->raf_angle = aleatoire(f) * 6.2831853f;
			f->raf_force = .25f + .3f * aleatoire(f);
		}
		f->rafale = 0.f;
		if (f->raf_active) {
			float u = (f->temps - f->raf_debut) / f->raf_duree;
			if (u >= 1.f) {
				f->raf_active = false;
				f->raf_prochaine = f->temps + 15.f + 30.f * aleatoire(f);
			} else {
				float env = sinf(3.14159265f * u);
				env *= env; // monte et retombe en douceur
				vx += env * f->raf_force * cosf(f->raf_angle);
				vy += env * f->raf_force * sinf(f->raf_angle);
				f->rafale = env * f->raf_force / .55f;
			}
		}
		f->vent_x += vx * secondes;
		f->vent_y += vy * secondes;
		float nv = fmaxf(hypotf(vx, vy), 1e-6f);
		f->vent_dx = vx / nv;
		f->vent_dy = vy / nv;
		// le feu prend : peu de braises quand on allume les cendres, puis de plus en plus sur ~35 s
		f->feu_age = f->actif[E_CENDRES] ? f->feu_age + secondes : 0.f;
	}

	// éclairs : sur les drops et une partie des gros coups, rares au calme ; au plus un toutes les 0,7 s, et chacun
	// n'éclaire la scène qu'une fois (lueur) : jamais plus de 3 flashs par seconde (règle épilepsie, WCAG)
	float asp = f->w && f->h ? (float)f->w / (float)f->h : 16.f / 9.f;
	{
		f->depuis_eclair += secondes;
		f->lueur = 0.f;
		for (int k = 0; k < NB_ECLAIRS; k++) {
			struct eclair *e = &f->eclairs[k];
			e->age += secondes;
			if (e->age > .6f)
				e->force = 0.f;
			if (e->force > 0.f && e->age < .36f)
				f->lueur += e->force * expf(-e->age * 9.f);
		}
		f->lueur = fminf(1.5f, f->lueur);
		// le curseur de fréquence touche les chances de départ ; au-delà de 100 %, il abaisse aussi les seuils
		// d'énergie (à 200 % : plus de zone morte entre le calme et les passages qui envoient).
		// Les 0,7 s d'écart et les 3 flashs par seconde restent la limite.
		float fq = f->frequence[E_ECLAIRS];
		float plus = fminf(1.f, fmaxf(0.f, fq - 1.f));
		float s_coup = .65f - .25f * plus, s_caisse = .55f - .2f * plus, s_calme = .45f - .05f * plus;
		if (f->actif[E_ECLAIRS] && fq > 0.f && f->depuis_eclair >= .7f && f->depuis_flash >= FLASH_MIN) {
			float r = aleatoire(f);
			if (drop)
				lance_eclair(f, 1.f, asp);
			else if (coup && act > s_coup && r < .3f * fq)
				lance_eclair(f, .7f + .3f * act, asp);
			else if (caisse && act > s_caisse && r < .2f * fq)
				lance_eclair(f, .6f + .3f * act, asp);
			else if (coup && act <= s_coup && act < fmaxf(s_calme, s_coup) && r < .04f * fq * (1.f + 3.f * plus))
				lance_eclair(f, .4f + .2f * plus, asp);
		}
	}
	f->pouls = fmaxf(f->pouls * powf(.85f, secondes * 60.f), coup ? 1.f : 0.f);
	{
		// jusqu'à 100 % : la part des kicks qui lancent un rayon ; au-delà : les caisses claires s'y ajoutent
		float fq = f->frequence[E_RAYONS];
		// un éclair parti à cette image et un rayon comptent pour un seul flash
		bool eclair_ici = f->actif[E_ECLAIRS] && f->depuis_eclair == 0.f;
		if (eclair_ici)
			f->depuis_flash = 0.f;
		bool part = (coup && aleatoire(f) < fq) || (caisse && aleatoire(f) < fq - 1.f);
		part = part && (eclair_ici || f->depuis_flash >= FLASH_MIN);
		if (part && f->actif[E_RAYONS])
			f->depuis_flash = 0.f;
		f->rayons_k = fmaxf(f->rayons_k * powf(.82f, secondes * 30.f), part ? fmaxf(t->kick, t->snare) : 0.f);
		f->rayons_p = fmaxf(f->rayons_p * powf(.85f, secondes * 60.f), part ? 1.f : 0.f);
	}
	tick_fissures(f, secondes, drop, coup, act, asp);
	// palier du drop, câble, LED (banque d'effets : pas_carry)
	f->palier = drop ? 1.f : fmaxf(0.f, f->palier - secondes / (act > .55f ? 40.f : 3.f));
	{
		float bm = .6f * t->basse + .4f * t->basmed;
		float mod = fminf(2.f, fabsf(bm - f->bm_l) * 60.f * .1f);
		f->bm_l += (bm - f->bm_l) * fminf(1.f, secondes * 12.f);
		f->cable_ph += (.6f + 5.f * bm + 2.5f * mod + 3.f * f->palier) * secondes;
		f->tension = fmaxf(f->tension * powf(.82f, secondes * 60.f), coup ? 1.f : 0.f);
		for (int c = 0; c < 2; c++)
			if (f->claques[c][0] >= 0.f) {
				f->claques[c][0] += secondes;
				if (f->claques[c][0] >= .9f)
					f->claques[c][0] = -1.f;
			}
		if (caisse && act > .3f) {
			f->claques[f->claque_k][0] = 0.f;
			f->claques[f->claque_k][1] = (float)f->claque_k;
			f->claque_k = 1 - f->claque_k;
		}
		// LED : un vumètre sur la basse (kicks trop rares à détecter en DnB), calé sur les creux et les crêtes des
		// dernières secondes pour user toute sa hauteur quel que soit le genre ; le haut se mérite
		float x = .7f * t->basse + .3f * t->basmed;
		float ec = f->led_hi - f->led_lo;
		f->led_hi = fmaxf(x, f->led_hi - ec * secondes / 10.f);
		f->led_lo = fminf(x, f->led_lo + ec * secondes / 10.f);
		float dropf_ = f->n_drops && f->age_drop < 3.f ? expf(-f->age_drop * 3.f) : 0.f;
		float cible =
			powf(fmaxf(0.f, (x - f->led_lo) / (f->led_hi - f->led_lo + 1e-3f)), 1.45f) * .9f + .5f * dropf_;
		cible = fminf(1.f, cible);
		if (cible > f->led_niv)
			f->led_niv += (cible - f->led_niv) * fminf(1.f, secondes * 33.f);
		else
			f->led_niv = fmaxf(cible, f->led_niv - secondes * 3.f);
	}
	f->rot += (.1f + 1.2f * act + 2.f * t->kick * act) * secondes;
	f->mosh = fmaxf(f->mosh * powf(.9f, secondes * 60.f), (drop || (coup && act > .7f)) ? 1.f : 0.f);

	// l'onde : lissée dans le temps quand ça envoie, puis dans l'espace (fil, cercle)
	const float *brut = t->onde;
	float o[ANALYSE_ONDE];
	// test sur du J-core : le fil « bouge lentement » → la nervosité coupe sa mémoire et son lissage ;
	// 10 brut envahissait l'écran, l'échelle s'arrête à ce qu'elle a jugé juste (×0,6)
	float nv = .6f * fminf(1.f, fmaxf(0.f, f->nervosite / 10.f));
	float a = LISSAGE_ONDE * fminf(1.f, fmaxf(0.f, (act - .35f) / .4f)) * (1.f - .85f * nv);
	double e_brut = 0, e_lisse = 0;
	for (int k = 0; k < ANALYSE_ONDE; k++) {
		o[k] = f->onde_init ? a * f->onde_l[k] + (1.f - a) * brut[k] : brut[k];
		f->onde_l[k] = o[k];
		e_brut += brut[k] * brut[k];
		e_lisse += o[k] * o[k];
	}
	f->onde_init = true;
	float gain =
		fminf(2.5f, sqrtf((float)(e_brut / fmax(e_lisse, 1e-6)))); // le lissage aplatit : on rend l'amplitude
	float reac_f = reac * (1.f - .8f * nv);                            // le fil seul : le cercle garde son lissage
	lisse_onde(o, .025f + (.012f - .025f) * reac_f, reac_f, gain, f->onde_tex);
	lisse_onde(o, .03f + (.012f - .03f) * reac, reac, gain, f->onde_tex + ANALYSE_ONDE);

	// scanner : une onde à lui, posée (lissée dans le temps quelle que soit la nervosité), petite au repos, et de grands
	// sauts secs sur les coups ; chaque image pousse une ligne dans l'historique
	if (f->actif[E_SCANNER]) {
		float s_[256];
		for (int k = 0; k < 256; k++)
			s_[k] = .5f * (o[2 * k] + o[2 * k + 1]);
		for (int k = 0; k < 256; k++) {
			float somme = 0.f;
			for (int j = -3; j <= 3; j++) {
				int m = k + j;
				somme += s_[m < 0 ? 0 : (m > 255 ? 255 : m)];
			}
			somme /= 7.f;
			f->scan_l[k] = f->scan_init ? f->scan_l[k] + (somme - f->scan_l[k]) * .3f : somme;
		}
		f->scan_init = true;
		memmove(f->scan + SCAN_L, f->scan, (SCAN_H - 1) * SCAN_L * sizeof(float));
		memcpy(f->scan, f->scan_l, 256 * sizeof(float));
		float dropf_ = f->n_drops && f->age_drop < 3.f ? expf(-f->age_drop * 3.f) : 0.f;
		float pic = powf(t->kick, 1.5f) * .26f + powf(t->snare, 1.5f) * .15f + .09f * dropf_;
		f->scan[256] = (.022f + .038f * reac + pic) * (1.f - .6f * t->sil);
		f->scan[257] = 0.f;
		for (int j = 1; j < SCAN_H; j++)
			f->scan[j * SCAN_L + 257] += secondes;
	}

#ifdef FRACAS_TRACES
	static float chrono;
	if ((chrono += secondes) > 2.f) {
		chrono = 0.f;
		obs_log(LOG_INFO, "trame %llu act %.2f vol %.2f kicks %u drops %u", (unsigned long long)t->indice, act,
			t->vol, t->n_kick, t->n_drop);
	}
#endif
}

#define PF(e, nom, v) gs_effect_set_float(gs_effect_get_param_by_name(e, nom), v)

static void filtre_rendu(void *data, gs_effect_t *unused)
{
	UNUSED_PARAMETER(unused);
	struct filtre *f = data;
	obs_source_t *cible = obs_filter_get_target(f->context);
	uint32_t w = obs_source_get_base_width(cible), h = obs_source_get_base_height(cible);
	if (!w || !h) {
		obs_source_skip_video_filter(f->context);
		return;
	}

	// 1. l'image à filtrer, dans une texture
	if (!obs_source_process_filter_begin(f->context, GS_RGBA, OBS_NO_DIRECT_RENDERING))
		return;
	gs_texrender_reset(f->entree);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
	if (gs_texrender_begin(f->entree, w, h)) {
		gs_ortho(0.f, (float)w, 0.f, (float)h, -100.f, 100.f);
		obs_source_process_filter_end(f->context, obs_get_base_effect(OBS_EFFECT_DEFAULT), w, h);
		gs_texrender_end(f->entree);
	}

	// couleur automatique : on lit la mesure lancée il y a quelques images (sans bloquer la carte graphique),
	// puis on réduit l'image à 64 x 36 et on la recopie pour la prochaine lecture
	bool premiere = !f->couche_faite;
	f->couche_faite = true;
	if (f->couleur_auto && premiere) {
		uint8_t *px;
		uint32_t pas;
		if (f->lecture_prete && gs_stagesurface_map(f->lecture, &px, &pas)) {
			couleur_dominante(px, pas, &f->couleur_cible);
			gs_stagesurface_unmap(f->lecture);
			f->lecture_prete = false;
		}
		if (++f->compte_images >= 10) {
			f->compte_images = 0;
			gs_texrender_reset(f->petit);
			if (gs_texrender_begin(f->petit, PETIT_L, PETIT_H)) {
				gs_ortho(0.f, (float)w, 0.f, (float)h, -100.f, 100.f);
				gs_effect_t *def = obs_get_base_effect(OBS_EFFECT_DEFAULT);
				gs_effect_set_texture(gs_effect_get_param_by_name(def, "image"),
						      gs_texrender_get_texture(f->entree));
				while (gs_effect_loop(def, "Draw"))
					gs_draw_sprite(gs_texrender_get_texture(f->entree), 0, w, h);
				gs_texrender_end(f->petit);
				gs_stage_texture(f->lecture, gs_texrender_get_texture(f->petit));
				f->lecture_prete = true;
			}
		}
	}

	// 2. la couche, qui relit celle de l'image précédente
	const struct analyse_trame *t = &f->t;
	float dropf = f->n_drops && f->age_drop < 3.f ? expf(-f->age_drop * 3.f) : 0.f;
	float reac = lisse01(.25f, .85f, t->act);
	float creux = t->sil * (1.f - dropf);
	float m = fminf(1.f, 1.2f * dropf); // le rouge revient en accent sur les drops
	struct vec4 col;
	const struct vec4 *base = f->couleur_auto ? &f->couleur_image : &f->couleur;
	vec4_set(&col, base->x + (ROUGE.x - base->x) * m, base->y + (ROUGE.y - base->y) * m,
		 base->z + (ROUGE.z - base->z) * m, 1.f);
	struct vec2 res;
	vec2_set(&res, (float)w, (float)h);
	float wf[NB_EFFETS];
	for (int e = 0; e < NB_EFFETS; e++)
		wf[e] = f->actif[e] ? f->force[e] : 0.f;

	// nouvelle taille, ou scène qu'on réaffiche après un moment : couches remises à zéro (pas de vieilles traînées)
	bool revient = premiere && f->temps - f->dernier_rendu > .25f;
	if (premiere)
		f->dernier_rendu = f->temps;
	if (premiere && (f->w != w || f->h != h || revient)) {
		f->w = w;
		f->h = h;
		for (int k = 0; k < 2; k++) {
			gs_texrender_reset(f->couches[k]);
			if (gs_texrender_begin(f->couches[k], w, h)) {
				struct vec4 zero;
				vec4_zero(&zero);
				gs_clear(GS_CLEAR_COLOR, &zero, 0.f, 0);
				gs_texrender_end(f->couches[k]);
			}
		}
	}
	// aux passages suivants de la même image, on réutilise la couche qui vient d'être dessinée
	int i_cur = premiere ? f->cur : 1 - f->cur;
	gs_texrender_t *cur = f->couches[i_cur], *prec = f->couches[1 - i_cur];
	gs_texture_set_image(f->t_onde, (const uint8_t *)f->onde_tex, ANALYSE_ONDE * sizeof(float), false);
	if (f->actif[E_SCANNER])
		gs_texture_set_image(f->t_scan, (const uint8_t *)f->scan, SCAN_L * sizeof(float), false);
	gs_effect_t *ec = f->e_couche;
	gs_effect_set_texture(gs_effect_get_param_by_name(ec, "onde"), f->t_onde);
	gs_effect_set_texture(gs_effect_get_param_by_name(ec, "prev"), gs_texrender_get_texture(prec));
	gs_effect_set_vec2(gs_effect_get_param_by_name(ec, "res"), &res);
	gs_effect_set_vec4(gs_effect_get_param_by_name(ec, "couleur"), &col);
	PF(ec, "bass", t->basse);
	PF(ec, "act", t->act);
	PF(ec, "kick", t->kick);
	PF(ec, "snare", t->snare);
	PF(ec, "kickN", (float)t->n_kick);
	PF(ec, "snareN", (float)t->n_snare);
	PF(ec, "dropN", (float)f->n_drops);
	PF(ec, "dropF", dropf);
	PF(ec, "creux", creux);
	PF(ec, "reac", reac);
	PF(ec, "rot", f->rot);
	PF(ec, "mosh", f->mosh);
	PF(ec, "w_fil", wf[E_FIL]);
	PF(ec, "w_cercle", wf[E_CERCLE]);
	PF(ec, "w_brulure", wf[E_BRULURE]);
	PF(ec, "w_datamosh", wf[E_DATAMOSH]);
	PF(ec, "w_cendres", wf[E_CENDRES]);
	PF(ec, "nervosite", f->nervosite);
	PF(ec, "dechirure", f->dechirure);
	PF(ec, "w_cable", wf[E_CABLE]);
	PF(ec, "w_scanner", wf[E_SCANNER]);
	PF(ec, "palier", f->palier);
	{
		struct vec4 v4;
		vec4_set(&v4, f->cable_ph, f->tension, 0.f, 0.f);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ec, "cable_etat"), &v4);
		vec4_set(&v4, f->claques[0][0], f->claques[0][1], 0.f, 0.f);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ec, "claque0"), &v4);
		vec4_set(&v4, f->claques[1][0], f->claques[1][1], 0.f, 0.f);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ec, "claque1"), &v4);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ec, "scan_bords"), &f->scan_bords);
		gs_effect_set_texture(gs_effect_get_param_by_name(ec, "scan"), f->t_scan);
	}
	PF(ec, "temps", f->temps);
	PF(ec, "rafale", f->rafale);
	PF(ec, "feu", powf(fminf(1.f, f->feu_age / 35.f), 1.5f));
	struct vec2 v2;
	vec2_set(&v2, f->vent_x, f->vent_y);
	gs_effect_set_vec2(gs_effect_get_param_by_name(ec, "vent_dep"), &v2);
	vec2_set(&v2, f->vent_dx, f->vent_dy);
	gs_effect_set_vec2(gs_effect_get_param_by_name(ec, "vent"), &v2);
	if (premiere)
		gs_texrender_reset(cur);
	if (premiere && gs_texrender_begin(cur, w, h)) {
		gs_ortho(0.f, (float)w, 0.f, (float)h, -100.f, 100.f);
		while (gs_effect_loop(ec, "Draw"))
			gs_draw_sprite(NULL, 0, w, h);
		gs_texrender_end(cur);
	}
	if (premiere)
		f->cur = 1 - f->cur;
	gs_blend_state_pop();

	// 3. composition sur l'image, impacts, corruption
	gs_effect_t *ei = f->e_impact;
	gs_texture_t *t_entree = gs_texrender_get_texture(f->entree);
	gs_effect_set_texture(gs_effect_get_param_by_name(ei, "image"), t_entree);
	gs_effect_set_texture(gs_effect_get_param_by_name(ei, "couche"), gs_texrender_get_texture(cur));
	gs_effect_set_vec2(gs_effect_get_param_by_name(ei, "res"), &res);
	float formes = 0.f;
	for (int e = E_FIL; e <= E_SCANNER; e++) // les LED restent sur les côtés : l'image n'a pas à reculer pour elles
		formes = fmaxf(formes, fminf(1.f, wf[e]));
	PF(ei, "temps", f->temps);
	PF(ei, "bass", t->basse);
	PF(ei, "kick", t->kick);
	PF(ei, "snare", t->snare);
	PF(ei, "act", t->act);
	PF(ei, "dropF", dropf);
	PF(ei, "snareN", (float)t->n_snare);
	PF(ei, "w_impacts", wf[E_IMPACTS]);
	PF(ei, "w_corruption", wf[E_CORRUPTION]);
	PF(ei, "recul", f->recul_max * formes * fminf(1.f, fmaxf(0.f, (t->act - .3f) / .6f)));
	PF(ei, "voile", f->voile);
	gs_effect_set_vec4(gs_effect_get_param_by_name(ei, "couleur"), &col);
	PF(ei, "creux", creux);
	PF(ei, "kickN", (float)t->n_kick);
	PF(ei, "dropN", (float)f->n_drops);
	PF(ei, "pouls", f->rayons_p);
	PF(ei, "rayons_k", f->rayons_k);
	PF(ei, "nervosite", f->nervosite);
	PF(ei, "lueur", f->lueur);
	PF(ei, "w_eclairs", wf[E_ECLAIRS]);
	PF(ei, "w_rayons", wf[E_RAYONS]);
	PF(ei, "w_fissures", wf[E_FISSURES]);
	PF(ei, "w_led", wf[E_LED]);
	{
		struct vec4 v4;
		vec4_set(&v4, f->led_niv, 0.f, (float)f->led_mode, 0.f);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ei, "led"), &v4);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ei, "led_bords"), &f->led_bords);
		vec4_set(&v4, f->led_couleur.x, f->led_couleur.y, f->led_couleur.z, f->led_auto ? 0.f : 1.f);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ei, "led_coul"), &v4);
	}
	for (int k = 0; k < NB_FISSURES; k++) {
		char nom[16];
		snprintf(nom, sizeof(nom), "fissure%d", k);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ei, nom), &f->fissures[k]);
	}
	if (f->traces_neuves) {
		gs_texture_set_image(f->t_eclairs, (const uint8_t *)f->traces, TRACE_N * 4 * sizeof(float), false);
		f->traces_neuves = false;
	}
	gs_effect_set_texture(gs_effect_get_param_by_name(ei, "traces"), f->t_eclairs);
	for (int k = 0; k < NB_ECLAIRS; k++) {
		const struct eclair *e = &f->eclairs[k];
		char nom[16];
		struct vec4 b, tr;
		vec4_set(&b, e->age, e->graine, e->force, 0.f);
		vec4_set(&tr, e->ax, e->ay, e->bx, e->by);
		snprintf(nom, sizeof(nom), "eclair%d", k);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ei, nom), &b);
		snprintf(nom, sizeof(nom), "trajet%d", k);
		gs_effect_set_vec4(gs_effect_get_param_by_name(ei, nom), &tr);
	}

	PF(ei, "strobe", 0.f);
	PF(ei, "inversion", 0.f);
	while (gs_effect_loop(ei, "Draw"))
		gs_draw_sprite(t_entree, 0, w, h);
}

struct obs_source_info filtre_effets_info = {
	.id = "fracas_filtre",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = filtre_nom,
	.create = filtre_creer,
	.destroy = filtre_detruire,
	.update = filtre_maj,
	.get_defaults = filtre_defauts,
	.get_properties = filtre_proprietes,
	.video_tick = filtre_tick,
	.video_render = filtre_rendu,
};
