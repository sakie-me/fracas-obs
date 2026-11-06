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

#include "analyse.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define N_FFT 2048
#define NIV_BLOCS_S 5        // mesures de niveau par seconde
#define NIV_ECOUTE_S 180.f   // le niveau retenu perd 6 dB en 3 minutes sans passage plus fort
#define NIV_CIBLE .25f       // mesuré à .15 puis .25 : à .25, les drops reviennent même 24 dB plus bas (minimal, prog : .16 à .24)
#define NIV_PLANCHER .001f   // -60 dB
#define NIV_GAIN_MAX 31.6f   // +30 dB au plus
#define NIV_MONTEE 1.0116f   // +0,1 dB par mesure, soit 0,5 dB/s
#ifndef TAU_QUANTILE
#define TAU_QUANTILE 900.0 // s : mémoire des seuils glissants (l'analyse hors ligne regardait tout le set) ; réglé sur le set
#endif
// Tous styles (house, techno, DnB, dubstep…) : réglages vérifiés sur 8 sets de genres différents.
// Kick : seuil = le plus bas entre « un des 4 % plus forts sauts récents » (règle d'origine) et un saut fixe
// d'énergie (×1,65). Sans ce plafond, un kick sur chaque temps (house, techno) en faisait rater la moitié.
#define SAUT_KICK .5f
// Densité de coups : relative au set en cours (son 90e centile récent) et non plus un nombre fixe par seconde,
// sinon la house et la techno, qui tapent sans arrêt, saturaient l'activité en permanence.
#define DENSITE_Q .90f
#define R (ANALYSE_FPS / 30) // les réglages d'origine sont pensés à 30 i/s
#define HIST 256             // historique du volume, en trames (≥ 3 s + 0,4 s)

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ---------- Quantile glissant : histogramme à oubli exponentiel ----------
// Remplace np.percentile(v, p) sur tout le morceau. Ajout en O(1) (poids croissant), lecture en O(cases).
struct quantile {
	float lo, pas;
	int nb, log_;
	double *h, total, poids, oubli;
};

static void q_init(struct quantile *q, float lo, float hi, int nb, int log_, double ajouts_par_s)
{
	q->lo = lo;
	q->pas = (hi - lo) / (float)nb;
	q->nb = nb;
	q->log_ = log_;
	q->h = calloc((size_t)nb, sizeof(double));
	q->total = 0.0;
	q->poids = 1.0;
	q->oubli = exp(-1.0 / (TAU_QUANTILE * ajouts_par_s));
}

static void q_ajoute(struct quantile *q, float x)
{
	float v = q->log_ ? log10f(fmaxf(x, 1e-12f)) : x;
	int b = (int)((v - q->lo) / q->pas);
	b = b < 0 ? 0 : (b >= q->nb ? q->nb - 1 : b);
	q->h[b] += q->poids;
	q->total += q->poids;
	q->poids /= q->oubli; // les ajouts récents pèsent plus : même effet qu'un oubli de tout l'histogramme
	if (q->poids > 1e200) {
		for (int i = 0; i < q->nb; i++)
			q->h[i] /= q->poids;
		q->total /= q->poids;
		q->poids = 1.0;
	}
}

static float q_lit(const struct quantile *q, float p)
{
	if (q->total <= 0.0)
		return q->log_ ? 0.f : q->lo;
	double cible = p * q->total, cum = 0.0;
	int b = 0;
	for (; b < q->nb - 1; b++) {
		if (cum + q->h[b] >= cible)
			break;
		cum += q->h[b];
	}
	double frac = q->h[b] > 0 ? (cible - cum) / q->h[b] : 0.5;
	float v = q->lo + ((float)b + (float)fmin(fmax(frac, 0.0), 1.0)) * q->pas;
	return q->log_ ? powf(10.f, v) : v;
}

// Valeurs de départ des seuils glissants, aux points P_GRAINE_POIDS de leur distribution sur 8 sets de genres
// différents mis bout à bout (dark, house, DnB, hard techno, dubstep, jcore, minimal, progressive : 8 h 30),
// chacun ramené au même volume moyen (-15,5 dB) : les enregistrements variaient de 10 dB entre eux. Sans elles, le début d'un set calme serait pris pour un passage fort
// le temps que les seuils se calent. Elles pèsent comme 5 min d'écoute, puis s'effacent avec l'oubli.
// Ordre : celui de quantiles() plus bas. Régénérées par outils/graines.sh.
#define NB_GRAINES 12
static const float P_GRAINE_POIDS[NB_GRAINES] = {.1f, .1f, .1f, .1f, .1f, .1f, .1f, .1f, .1f, .08f, .018f, .002f};
static const float GRAINES[][NB_GRAINES] = {
	{0.2538f, 4.587f, 14.21f, 28.47f, 43.69f, 59.16f, 75.18f, 92.63f, 114.8f, 143.7f, 194.9f, 266.2f},
	{1.593f, 4.975f, 7.246f, 9.275f, 11.35f, 13.61f, 16.29f, 19.67f, 24.89f, 35.13f, 59.f, 81.27f},
	{0.3915f, 1.546f, 2.512f, 3.469f, 4.486f, 5.607f, 6.865f, 8.403f, 10.5f, 13.82f, 19.68f, 27.28f},
	{0.05615f, 0.3137f, 0.6219f, 0.9805f, 1.386f, 1.824f, 2.338f, 3.01f, 3.874f, 5.143f, 7.156f, 9.746f},
	{0.03564f, 0.08509f, 0.1197f, 0.1523f, 0.1835f, 0.2132f, 0.2421f, 0.2721f, 0.3087f, 0.3619f, 0.474f, 0.6953f},
	{0.1849f, 3.486f, 12.46f, 28.f, 45.21f, 63.03f, 81.07f, 101.4f, 127.6f, 162.2f, 220.7f, 301.1f},
	{0.09971f, 0.5579f, 1.035f, 1.577f, 2.177f, 2.831f, 3.571f, 4.505f, 5.719f, 7.554f, 10.65f, 15.17f},
	{0.09189f, 0.1909f, 0.2572f, 0.3236f, 0.3862f, 0.4317f, 0.4719f, 0.5122f, 0.5536f, 0.622f, 0.735f, 0.7895f},
	{0.08056f, 0.1767f, 0.2434f, 0.3095f, 0.3717f, 0.4269f, 0.4764f, 0.5243f, 0.5766f, 0.6506f, 0.7773f, 0.8975f},
	{0.1145f, 0.1932f, 0.2568f, 0.3208f, 0.3805f, 0.4332f, 0.4809f, 0.5274f, 0.5793f, 0.6533f, 0.7785f, 0.9008f},
	{0.004142f, 0.02394f, 0.04701f, 0.07399f, 0.1061f, 0.1451f, 0.1936f, 0.2553f, 0.3353f, 0.4389f, 0.5966f,
	 0.8261f},
	{-1.576f, -0.8922f, -0.5885f, -0.3973f, -0.2545f, -0.1423f, -0.05618f, 0.01196f, 0.1123f, 0.4944f, 1.616f,
	 3.746f},
	{0.185f, 3.486f, 12.46f, 28.f, 45.21f, 63.03f, 81.07f, 101.4f, 127.6f, 162.2f, 220.7f, 301.1f},
	{-1.538f, -0.911f, -0.5956f, -0.4105f, -0.278f, -0.1703f, -0.0702f, 0.02556f, 0.1722f, 0.5717f, 1.541f, 2.898f},
	{1.276f, 3.559f, 5.193f, 6.608f, 7.995f, 9.465f, 11.14f, 13.29f, 16.49f, 22.64f, 37.63f, 53.87f},
	{-2.071f, -1.211f, -0.8173f, -0.5622f, -0.3729f, -0.2241f, -0.1044f, 0.01119f, 0.188f, 0.8482f, 2.481f, 4.624f},
	{0.006482f, 0.06537f, 0.1781f, 0.3479f, 0.5645f, 0.8127f, 1.131f, 1.561f, 2.151f, 3.1f, 4.849f, 6.803f},
	{0.009539f, 0.1292f, 0.2708f, 0.5193f, 0.6654f, 0.7872f, 1.014f, 1.115f, 1.331f, 1.504f, 1.727f, 2.013f},
};
#ifndef SECONDES_GRAINE
#define SECONDES_GRAINE 300.0
#endif

static void q_graine(struct quantile *q, const float *v, double ajouts_par_s)
{
	for (int k = 0; k < NB_GRAINES; k++) {
		float x = q->log_ ? log10f(fmaxf(v[k], 1e-12f)) : v[k];
		int b = (int)((x - q->lo) / q->pas);
		b = b < 0 ? 0 : (b >= q->nb ? q->nb - 1 : b);
		double w = P_GRAINE_POIDS[k] * SECONDES_GRAINE * ajouts_par_s;
		q->h[b] += w;
		q->total += w;
	}
}

// ---------- Détection des attaques (detecte() de l'analyse hors ligne, version causale) ----------
struct detecteur {
	float le[8]; // log-énergie des dernières trames
	struct quantile qd, qe;
	float pct, saut_max; // saut_max > 0 : plafond du seuil (saut d'énergie, en log)
	int refractaire;
	int64_t dernier;
};

static void det_init(struct detecteur *d, float pct, float saut_max, int refractaire)
{
	d->saut_max = saut_max;
	memset(d->le, 0, sizeof(d->le));
	q_init(&d->qd, -8.f, 12.f, 400, 0, ANALYSE_FPS);
	q_init(&d->qe, -9.f, 5.f, 280, 1, ANALYSE_FPS);
	d->pct = pct;
	d->refractaire = refractaire;
	d->dernier = -1000000000;
}

// Coup si l'énergie bondit au-dessus de ce qu'elle était 2 à 5 trames plus tôt. Hors ligne, le coup était placé
// au sommet de la hausse (il fallait connaître la trame suivante) ; ici il part dès que le seuil est franchi.
static int det_trame(struct detecteur *d, float e, int64_t i)
{
	float le = logf(e + 1e-6f);
	int coup = 0;
	if (i >= 5) {
		float ref = d->le[(i - 2) & 7];
		for (int k = 3; k <= 5; k++)
			ref = fmaxf(ref, d->le[(i - k) & 7]);
		float diff = le - ref;
		q_ajoute(&d->qd, diff);
		q_ajoute(&d->qe, e);
		float seuil = q_lit(&d->qd, d->pct);
		if (d->saut_max > 0.f)
			seuil = fminf(seuil, d->saut_max);
		if (diff > seuil && e > q_lit(&d->qe, .40f) && i - d->dernier >= d->refractaire) {
			coup = 1;
			d->dernier = i;
		}
	}
	d->le[i & 7] = le;
	return coup;
}

// ---------- L'analyseur ----------
enum { B_BASSE, B_BASMED, B_MED, B_AIGU, B_KICK, B_SNARE_CORPS, B_SNARE_CLAQUE, B_HAT, NB_BANDES };
static const float BANDES[NB_BANDES][2] = {{30, 120}, {120, 500}, {500, 2000},  {2000, 12000},
					   {40, 110}, {170, 350}, {1500, 5000}, {7000, 16000}};

struct analyse {
	uint32_t sr, hop;
	analyse_rappel_t rappel;
	void *param;
	float anneau[N_FFT];
	uint32_t pos, depuis;
	int64_t i;
	float fen[N_FFT], cs[N_FFT / 2], sn[N_FFT / 2], re[N_FFT], im[N_FFT];
	int ba[NB_BANDES], bb[NB_BANDES];
	struct quantile q_bande[4], q_rms, q_kick, q_claque, q_vlent, q_court, q_sil, q_crete;
	struct detecteur d_kick, d_snare, d_hat;
	float vol[HIST], coups[HIST]; // historiques par trame
	double s_dens, s_vlent, s_court;
	float act, sil;
	int64_t dernier_drop;
	struct quantile q_dens;
	struct analyse_trame t;
	// remise à niveau de l'entrée : voir niveau_bloc()
	double niv_somme;
	uint32_t niv_n, niv_bloc;
	float niv_maintien, niv_chute, gain;
};

// Tous les seuils glissants, dans l'ordre de GRAINES
static size_t quantiles(struct analyse *a, struct quantile **qs)
{
	struct quantile *l[] = {&a->q_bande[0], &a->q_bande[1], &a->q_bande[2], &a->q_bande[3], &a->q_rms,
				&a->q_kick,     &a->q_claque,   &a->q_vlent,    &a->q_court,    &a->q_sil,
				&a->q_crete,    &a->d_kick.qd,  &a->d_kick.qe,  &a->d_snare.qd, &a->d_snare.qe,
				&a->d_hat.qd,   &a->d_hat.qe,   &a->q_dens};
	memcpy(qs, l, sizeof(l));
	return sizeof(l) / sizeof(l[0]);
}

static void fft(struct analyse *a)
{
	float *re = a->re, *im = a->im;
	for (int i = 1, j = 0; i < N_FFT; i++) { // permutation par bits inversés
		int bit = N_FFT >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			float t = re[i];
			re[i] = re[j];
			re[j] = t;
			t = im[i];
			im[i] = im[j];
			im[j] = t;
		}
	}
	for (int lg = 2; lg <= N_FFT; lg <<= 1) {
		int demi = lg >> 1, pas = N_FFT / lg;
		for (int i = 0; i < N_FFT; i += lg)
			for (int k = 0; k < demi; k++) {
				float wr = a->cs[k * pas], wi = -a->sn[k * pas];
				int u = i + k, v = u + demi;
				float tr = re[v] * wr - im[v] * wi, ti = re[v] * wi + im[v] * wr;
				re[v] = re[u] - tr;
				im[v] = im[u] - ti;
				re[u] += tr;
				im[u] += ti;
			}
	}
}

static float norme(float v, float q)
{
	float x = v / (q + 1e-9f);
	return x < 0.f ? 0.f : (x > 1.5f ? 1.5f : x);
}

static float borne(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

struct analyse *analyse_creer(uint32_t frequence, analyse_rappel_t rappel, void *param)
{
	struct analyse *a = calloc(1, sizeof(*a));
	a->sr = frequence;
	a->hop = frequence / ANALYSE_FPS;
	a->gain = 1.f;
	a->niv_bloc = frequence / NIV_BLOCS_S;
	a->niv_chute = powf(10.f, -6.f / 20.f / (NIV_ECOUTE_S * NIV_BLOCS_S));
	a->rappel = rappel;
	a->param = param;
	for (int n = 0; n < N_FFT; n++)
		a->fen[n] = (float)(0.5 - 0.5 * cos(2.0 * M_PI * n / (N_FFT - 1))); // = np.hanning
	for (int k = 0; k < N_FFT / 2; k++) {
		a->cs[k] = (float)cos(2.0 * M_PI * k / N_FFT);
		a->sn[k] = (float)sin(2.0 * M_PI * k / N_FFT);
	}
	for (int b = 0; b < NB_BANDES; b++) { // cases FFT de chaque bande : freq >= a et < b
		a->ba[b] = (int)ceilf(BANDES[b][0] * N_FFT / (float)frequence);
		a->bb[b] = (int)ceilf(BANDES[b][1] * N_FFT / (float)frequence);
		if (a->bb[b] > N_FFT / 2 + 1)
			a->bb[b] = N_FFT / 2 + 1;
		if (a->bb[b] <= a->ba[b])
			a->bb[b] = a->ba[b] + 1;
	}
	for (int b = 0; b < 4; b++)
		q_init(&a->q_bande[b], -9.f, 5.f, 280, 1, ANALYSE_FPS);
	q_init(&a->q_rms, -9.f, 1.f, 200, 1, ANALYSE_FPS);
	q_init(&a->q_kick, -9.f, 5.f, 280, 1, ANALYSE_FPS);
	q_init(&a->q_claque, -9.f, 5.f, 280, 1, ANALYSE_FPS);
	q_init(&a->q_vlent, -6.f, 1.f, 140, 1, ANALYSE_FPS);
	q_init(&a->q_court, -6.f, 1.f, 140, 1, ANALYSE_FPS);
	q_init(&a->q_sil, -6.f, 1.f, 140, 1, ANALYSE_FPS);
	q_init(&a->q_crete, -6.f, 1.f, 140, 1, ANALYSE_FPS * ANALYSE_ONDE);
	det_init(&a->d_kick, .96f, SAUT_KICK, 6 * R);
	det_init(&a->d_snare, .96f, 0.f, 6 * R);
	det_init(&a->d_hat, .93f, 0.f, 3 * R);
	q_init(&a->q_dens, -3.f, 1.f, 120, 1, ANALYSE_FPS);
	a->dernier_drop = -1000000000;
	struct quantile *qs[18];
	size_t nb = quantiles(a, qs);
	for (size_t k = 0; k < nb && k < sizeof(GRAINES) / sizeof(GRAINES[0]); k++)
		q_graine(qs[k], GRAINES[k], qs[k] == &a->q_crete ? ANALYSE_FPS * ANALYSE_ONDE : ANALYSE_FPS);
	return a;
}

void analyse_detruire(struct analyse *a)
{
	if (!a)
		return;
	struct quantile *qs[18];
	size_t nb = quantiles(a, qs);
	for (size_t k = 0; k < nb; k++)
		free(qs[k]->h);
	free(a);
}

static void trame(struct analyse *a)
{
	int64_t i = ++a->i;
	struct analyse_trame *t = &a->t;
	// les N_FFT derniers échantillons, du plus ancien au plus récent
	double carre = 0.0;
	for (int n = 0; n < N_FFT; n++) {
		float x = a->anneau[(a->pos + n) % N_FFT];
		carre += (double)x * x;
		a->re[n] = x * a->fen[n];
		a->im[n] = 0.f;
	}
	fft(a);
	float E[NB_BANDES];
	for (int b = 0; b < NB_BANDES; b++) {
		double s = 0.0;
		for (int k = a->ba[b]; k < a->bb[b]; k++)
			s += (double)a->re[k] * a->re[k] + (double)a->im[k] * a->im[k];
		E[b] = (float)sqrt(s / (a->bb[b] - a->ba[b]));
	}
	float rms = (float)sqrt(carre / N_FFT);

	float *bandes[4] = {&t->basse, &t->basmed, &t->med, &t->aigu};
	for (int b = 0; b < 4; b++) {
		q_ajoute(&a->q_bande[b], E[b]);
		*bandes[b] = norme(E[b], q_lit(&a->q_bande[b], .99f));
	}
	q_ajoute(&a->q_rms, rms);
	t->vol = norme(rms, q_lit(&a->q_rms, .99f));
	q_ajoute(&a->q_kick, E[B_KICK]);
	q_ajoute(&a->q_claque, E[B_SNARE_CLAQUE]);
	float f_kick = borne(norme(E[B_KICK], q_lit(&a->q_kick, .99f)) * 1.2f, .3f, 1.f);
	float f_snare = borne(norme(E[B_SNARE_CLAQUE], q_lit(&a->q_claque, .99f)) * 1.2f, .3f, 1.f);

	t->coup_kick = (uint8_t)det_trame(&a->d_kick, E[B_KICK], i);
	t->coup_snare = (uint8_t)det_trame(&a->d_snare, E[B_SNARE_CORPS] * .5f + E[B_SNARE_CLAQUE], i);
	t->coup_hat = (uint8_t)det_trame(&a->d_hat, E[B_HAT], i);
	t->n_kick += t->coup_kick;
	t->n_snare += t->coup_snare;
	t->n_hat += t->coup_hat;
	t->kick = fmaxf(t->coup_kick ? f_kick : 0.f, t->kick * powf(.82f, 1.f / R));
	t->snare = fmaxf(t->coup_snare ? f_snare : 0.f, t->snare * powf(.78f, 1.f / R));
	t->hat = fmaxf(t->coup_hat ? 1.f : 0.f, t->hat * powf(.7f, 1.f / R));

	// historiques glissants : densité de coups (2 s), volume lent (1,5 s), court (0,25 s), avant (3 s, 0,4 s plus tôt)
	int h = (int)(i % HIST);
	a->vol[h] = t->vol;
	a->coups[h] = (float)(t->coup_kick + t->coup_snare);
	a->s_dens += a->coups[h] - (i >= 2 * ANALYSE_FPS ? a->coups[(i - 2 * ANALYSE_FPS) % HIST] : 0.f);
	a->s_vlent += t->vol - (i >= 3 * ANALYSE_FPS / 2 ? a->vol[(i - 3 * ANALYSE_FPS / 2) % HIST] : 0.f);
	a->s_court += t->vol - (i >= ANALYSE_FPS / 4 ? a->vol[(i - ANALYSE_FPS / 4) % HIST] : 0.f);
	float densite = (float)a->s_dens / 8.f;
	q_ajoute(&a->q_dens, densite + .01f);
	densite /= q_lit(&a->q_dens, DENSITE_Q) + 1e-3f;
	float vlent = (float)a->s_vlent / (1.5f * ANALYSE_FPS);
	float court = (float)a->s_court / (.25f * ANALYSE_FPS);

	// activité : volume lissé + densité de coups, puis montée rapide / descente lente
	q_ajoute(&a->q_vlent, vlent);
	float act = borne(.55f * norme(vlent, q_lit(&a->q_vlent, .95f)) + .45f * borne(densite, 0.f, 1.f), 0.f, 1.f);
	if (i == 1)
		a->act = act;
	a->act += (act > a->act ? .3f / (.3f * ANALYSE_FPS) * 3.f : 1.f / (1.5f * ANALYSE_FPS)) * (act - a->act);
	t->act = a->act;

	// drop : l'énergie bondit après une période nettement plus calme
	q_ajoute(&a->q_court, court);
	t->est_drop = 0;
	int64_t dec = (int64_t)(.4f * ANALYSE_FPS);
	if (i >= 4 * ANALYSE_FPS) {
		double s = 0.0;
		for (int64_t k = i - dec - 3 * ANALYSE_FPS + 1; k <= i - dec; k++)
			s += a->vol[k % HIST];
		float avant = (float)(s / (3 * ANALYSE_FPS));
		if (court > 2.f * avant + .05f && court > q_lit(&a->q_court, .55f) &&
		    i - a->dernier_drop > 8 * ANALYSE_FPS) {
			t->est_drop = 1;
			t->n_drop++;
			a->dernier_drop = i;
		}
	}
	t->drop = fmaxf(t->est_drop ? 1.f : 0.f, t->drop * powf(.985f, 1.f / R));

	// silence / respiration : le volume court terme s'effondre
	if (court > .01f)
		q_ajoute(&a->q_sil, court);
	float seuil = q_lit(&a->q_sil, .08f);
	float sil = borne((seuil * 1.5f - court) / (seuil * 1.5f + 1e-9f), 0.f, 1.f);
	a->sil += (sil > a->sil ? .5f : .25f) * (sil - a->sil);
	t->sil = a->sil;
	t->volc = norme(court, q_lit(&a->q_court, .99f));

	// forme d'onde : les 1536 derniers échantillons, moyennés par 3, ramenés à la crête récente
	for (int k = 0; k < ANALYSE_ONDE; k++) {
		float s = 0.f;
		for (int j = 0; j < 3; j++)
			s += a->anneau[(a->pos + N_FFT - 3 * ANALYSE_ONDE + 3 * k + j) % N_FFT];
		t->onde[k] = s / 3.f;
		q_ajoute(&a->q_crete, fabsf(t->onde[k]));
	}
	float crete = q_lit(&a->q_crete, .999f) + 1e-6f;
	for (int k = 0; k < ANALYSE_ONDE; k++)
		t->onde[k] = borne(t->onde[k] / crete, -1.5f, 1.5f);

	t->indice = (uint64_t)i;
	if (a->rappel)
		a->rappel(a->param, t);
}

#ifdef ANALYSE_DEV
#include <stdio.h>
// Outil de mise au point : les quantiles de chaque seuil glissant (pour régler les valeurs de départ)
void analyse_dev_quantiles(struct analyse *a, FILE *f)
{
	static const float P[] = {.05f, .15f, .25f, .35f, .45f, .55f, .65f, .75f, .85f, .94f, .99f, .999f};
	struct quantile *qs[18];
	size_t nb = quantiles(a, qs);
	for (size_t k = 0; k < nb; k++) {
		fprintf(f, "{");
		for (size_t j = 0; j < sizeof(P) / sizeof(P[0]); j++)
			fprintf(f, "%s%.4g", j ? ", " : "", q_lit(qs[k], P[j]));
		fprintf(f, "},\n");
	}
}
#endif

// Une source réglée plus bas qu'un master (fader baissé, retour à -12 dB) ne doit pas perdre ses drops :
// si le niveau le plus fort entendu ces dernières minutes reste sous NIV_CIBLE, l'analyse remonte le son pour
// elle seule (rien ne change à ce qu'OBS diffuse). Montée lente pour ne pas gonfler une intro, descente
// immédiate dès que ça tape. Une source déjà assez forte garde un gain de 1 : l'analyse ne change pas.
static void niveau_bloc(struct analyse *a)
{
	float r = (float)sqrt(a->niv_somme / a->niv_n);
	a->niv_somme = 0.0;
	a->niv_n = 0;
	if (r < NIV_PLANCHER) // silence ou souffle : on garde le réglage, on ne remonte pas le bruit de fond
		return;
	a->niv_maintien = fmaxf(r, a->niv_maintien * a->niv_chute);
	float vise = borne(NIV_CIBLE / a->niv_maintien, 1.f, NIV_GAIN_MAX);
	float monte = a->gain * NIV_MONTEE;
	a->gain = vise < monte ? vise : monte;
}

void analyse_pousser(struct analyse *a, const float *mono, size_t n)
{
	for (size_t k = 0; k < n; k++) {
		float x = isfinite(mono[k]) ? mono[k]
					    : 0.f; // un seul NaN figerait toute l'analyse jusqu'au redémarrage
		a->niv_somme += (double)x * x;
		if (++a->niv_n >= a->niv_bloc)
			niveau_bloc(a);
		a->anneau[a->pos] = x * a->gain;
		a->pos = (a->pos + 1) % N_FFT;
		if (++a->depuis >= a->hop) {
			a->depuis = 0;
			trame(a);
		}
	}
}
