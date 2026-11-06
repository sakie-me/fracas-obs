/*
Fracas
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

// La liste des effets en arbre : flèche, case et nom sur la même ligne, réglages dépliés dessous. Les propriétés d'OBS ne
// savent pas faire ça : la liste prend la place d'un bouton dans leur fenêtre. Si une version d'OBS change la façon dont
// cette fenêtre est construite, le bouton reste et ouvre la même liste dans une fenêtre à part. Les curseurs sont construits à partir des mêmes descriptions que
// le filtre (fracas_bloc_effet) : un réglage ajouté là-bas apparaît ici sans rien changer.

#include "panneau-effets.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QEvent>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>
#include <string>
#include <vector>

// ce qui est déplié, par filtre : OBS reconstruit sa fenêtre après un préréglage, il ne faut pas tout replier pour autant
static QHash<obs_source_t *, QSet<int>> &effets_ouverts()
{
	static QHash<obs_source_t *, QSet<int>> h;
	return h;
}

class ListeEffets : public QWidget {
	obs_source_t *filtre_brut;
	obs_weak_source_t *faible;
	std::vector<std::function<void(obs_data_t *)>> relire;
	std::vector<QSlider *> curseurs;
	std::string dernier;
	bool chargement = false;

	// écrit un seul réglage : OBS le fusionne avec les autres et prévient le filtre
	void ecrire(const std::function<void(obs_data_t *)> &f)
	{
		if (chargement)
			return;
		obs_source_t *s = obs_weak_source_get_source(faible);
		if (!s)
			return;
		obs_data_t *d = obs_data_create();
		f(d);
		obs_source_update(s, d);
		obs_data_release(d);
		obs_source_release(s);
	}

	void ajouter_curseur(obs_property_t *p, QFormLayout *form)
	{
		std::string nom = obs_property_name(p);
		std::string suffixe = obs_property_int_suffix(p) ? obs_property_int_suffix(p) : "";
		int pas = obs_property_int_step(p);
		QWidget *ligne = new QWidget;
		QHBoxLayout *h = new QHBoxLayout(ligne);
		h->setContentsMargins(0, 0, 0, 0);
		QSlider *c = new QSlider(Qt::Horizontal);
		c->setRange(obs_property_int_min(p), obs_property_int_max(p));
		c->setSingleStep(pas);
		c->setPageStep(pas);
		QLabel *valeur = new QLabel;
		valeur->setMinimumWidth(valeur->fontMetrics().horizontalAdvance("-1000 %"));
		valeur->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		h->addWidget(c, 1);
		h->addWidget(valeur);
		curseurs.push_back(c);
		c->installEventFilter(this);
		auto afficher = [valeur, suffixe](int v) {
			valeur->setText(QString::number(v) + QString::fromStdString(suffixe));
		};
		connect(c, &QSlider::valueChanged, this, [this, nom, afficher](int v) {
			afficher(v);
			ecrire([&](obs_data_t *d) { obs_data_set_int(d, nom.c_str(), v); });
		});
		relire.push_back([c, nom, afficher](obs_data_t *r) {
			int v = (int)obs_data_get_int(r, nom.c_str());
			c->setValue(v);
			afficher(v);
		});
		form->addRow(QString::fromUtf8(obs_property_description(p)), ligne);
	}

	void ajouter_case(obs_property_t *p, QFormLayout *form)
	{
		std::string nom = obs_property_name(p);
		QCheckBox *b = new QCheckBox(QString::fromUtf8(obs_property_description(p)));
		connect(b, &QCheckBox::toggled, this,
			[this, nom](bool v) { ecrire([&](obs_data_t *d) { obs_data_set_bool(d, nom.c_str(), v); }); });
		relire.push_back([b, nom](obs_data_t *r) { b->setChecked(obs_data_get_bool(r, nom.c_str())); });
		form->addRow(b);
	}

	void ajouter_liste(obs_property_t *p, QFormLayout *form)
	{
		std::string nom = obs_property_name(p);
		QComboBox *l = new QComboBox;
		l->installEventFilter(this);
		size_t n = obs_property_list_item_count(p);
		for (size_t k = 0; k < n; k++)
			l->addItem(QString::fromUtf8(obs_property_list_item_name(p, k)),
				   QVariant::fromValue((qlonglong)obs_property_list_item_int(p, k)));
		connect(l, &QComboBox::currentIndexChanged, this, [this, l, nom](int) {
			long long v = l->currentData().toLongLong();
			ecrire([&](obs_data_t *d) { obs_data_set_int(d, nom.c_str(), v); });
		});
		relire.push_back([l, nom](obs_data_t *r) {
			int k = l->findData(QVariant::fromValue((qlonglong)obs_data_get_int(r, nom.c_str())));
			if (k >= 0)
				l->setCurrentIndex(k);
		});
		form->addRow(QString::fromUtf8(obs_property_description(p)), l);
	}

	static void teinter_bouton(QPushButton *b, unsigned int abgr)
	{
		QColor c(abgr & 0xFF, (abgr >> 8) & 0xFF, (abgr >> 16) & 0xFF);
		b->setText(c.name(QColor::HexRgb).toUpper());
		b->setStyleSheet(QString("background-color: %1; color: %2;")
					 .arg(c.name(), c.lightness() > 128 ? "black" : "white"));
	}

	// les couleurs d'OBS sont rangées à l'envers : 0xAABBGGRR
	void ajouter_couleur(obs_property_t *p, QFormLayout *form)
	{
		std::string nom = obs_property_name(p);
		QPushButton *b = new QPushButton;
		connect(b, &QPushButton::clicked, this, [this, b, nom]() {
			obs_source_t *s = obs_weak_source_get_source(faible);
			if (!s)
				return;
			obs_data_t *r = obs_source_get_settings(s);
			unsigned int v = (unsigned int)obs_data_get_int(r, nom.c_str());
			obs_data_release(r);
			obs_source_release(s);
			QColor c = QColorDialog::getColor(QColor(v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF), this);
			if (!c.isValid())
				return;
			unsigned int abgr = 0xFF000000u | ((unsigned int)c.blue() << 16) |
					    ((unsigned int)c.green() << 8) | (unsigned int)c.red();
			teinter_bouton(b, abgr);
			ecrire([&](obs_data_t *d) { obs_data_set_int(d, nom.c_str(), (long long)abgr); });
		});
		relire.push_back(
			[b, nom](obs_data_t *r) { teinter_bouton(b, (unsigned int)obs_data_get_int(r, nom.c_str())); });
		form->addRow(QString::fromUtf8(obs_property_description(p)), b);
	}

	void ajouter_effet(int e, QVBoxLayout *liste)
	{
		std::string cle = fracas_cle_effet(e);
		std::string texte = "Effet." + cle;

		QWidget *ligne = new QWidget;
		QHBoxLayout *h = new QHBoxLayout(ligne);
		h->setContentsMargins(0, 0, 0, 0);
		h->setSpacing(4);
		QToolButton *fleche = new QToolButton;
		fleche->setAutoRaise(true);
		fleche->setArrowType(Qt::RightArrow);
		QCheckBox *allume = new QCheckBox(QString::fromUtf8(obs_module_text(texte.c_str())));
		h->addWidget(fleche);
		h->addWidget(allume);
		h->addStretch(1);
		liste->addWidget(ligne);

		QWidget *reglages = new QWidget;
		QFormLayout *form = new QFormLayout(reglages);
		form->setContentsMargins(28, 2, 4, 8);
		form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
		obs_properties_t *bloc = fracas_bloc_effet(e);
		for (obs_property_t *p = obs_properties_first(bloc); p; obs_property_next(&p)) {
			switch (obs_property_get_type(p)) {
			case OBS_PROPERTY_INT:
				ajouter_curseur(p, form);
				break;
			case OBS_PROPERTY_BOOL:
				ajouter_case(p, form);
				break;
			case OBS_PROPERTY_LIST:
				ajouter_liste(p, form);
				break;
			case OBS_PROPERTY_COLOR:
				ajouter_couleur(p, form);
				break;
			default:
				break;
			}
		}
		obs_properties_destroy(bloc);
		reglages->hide();
		liste->addWidget(reglages);

		if (effets_ouverts().value(filtre_brut).contains(e)) {
			reglages->show();
			fleche->setArrowType(Qt::DownArrow);
		}
		connect(fleche, &QToolButton::clicked, this, [this, e, fleche, reglages]() {
			bool ouvrir = reglages->isHidden();
			reglages->setVisible(ouvrir);
			fleche->setArrowType(ouvrir ? Qt::DownArrow : Qt::RightArrow);
			if (ouvrir)
				effets_ouverts()[filtre_brut].insert(e);
			else
				effets_ouverts()[filtre_brut].remove(e);
		});
		connect(allume, &QCheckBox::toggled, this,
			[this, cle](bool v) { ecrire([&](obs_data_t *d) { obs_data_set_bool(d, cle.c_str(), v); }); });
		relire.push_back(
			[allume, cle](obs_data_t *r) { allume->setChecked(obs_data_get_bool(r, cle.c_str())); });
	}

	// relit les réglages s'ils ont changé ailleurs (un préréglage, un profil), et se ferme si le filtre a disparu
	void surveiller()
	{
		obs_source_t *s = obs_weak_source_get_source(faible);
		if (!s || obs_source_removed(s)) {
			obs_source_release(s);
			if (sur_disparition)
				sur_disparition();
			return;
		}
		for (QSlider *c : curseurs)
			if (c->isSliderDown()) {
				obs_source_release(s);
				return;
			}
		obs_data_t *r = obs_source_get_settings(s);
		const char *j = obs_data_get_json(r);
		if (j && dernier != j) {
			dernier = j;
			chargement = true;
			for (auto &f : relire)
				f(r);
			chargement = false;
		}
		obs_data_release(r);
		obs_source_release(s);
	}

protected:
	// la molette fait défiler la liste, elle ne change pas un curseur au passage
	bool eventFilter(QObject *o, QEvent *ev) override
	{
		if (ev->type() == QEvent::Wheel) {
			ev->ignore();
			return true;
		}
		return QWidget::eventFilter(o, ev);
	}

public:
	std::function<void()> sur_disparition;

	ListeEffets(obs_source_t *filtre, QWidget *parent) : QWidget(parent), filtre_brut(filtre)
	{
		faible = obs_source_get_weak_source(filtre);
		QVBoxLayout *liste = new QVBoxLayout(this);
		liste->setContentsMargins(0, 0, 0, 0);
		liste->setSpacing(0);
		for (int e = 0; e < fracas_nb_effets(); e++)
			ajouter_effet(e, liste);

		surveiller();
		QTimer *minuterie = new QTimer(this);
		connect(minuterie, &QTimer::timeout, this, [this]() { surveiller(); });
		minuterie->start(300);
	}

	~ListeEffets() override { obs_weak_source_release(faible); }
};

// la fenêtre de secours, si la liste n'a pas pu prendre la place du bouton
class Panneau : public QDialog {
public:
	Panneau(obs_source_t *filtre, QWidget *parent) : QDialog(parent, Qt::Window)
	{
		setAttribute(Qt::WA_DeleteOnClose);
		obs_source_t *source = obs_filter_get_parent(filtre);
		QString titre = QString::fromUtf8(obs_module_text("Effets.Titre"));
		if (source)
			titre += QString(" : ") + QString::fromUtf8(obs_source_get_name(source));
		setWindowTitle(titre);
		resize(460, 560);

		QWidget *contenu = new QWidget;
		QVBoxLayout *v = new QVBoxLayout(contenu);
		ListeEffets *liste = new ListeEffets(filtre, contenu);
		liste->sur_disparition = [this]() {
			close();
		};
		v->addWidget(liste);
		v->addStretch(1);

		QScrollArea *defilement = new QScrollArea;
		defilement->setWidget(contenu);
		defilement->setWidgetResizable(true);
		defilement->setFrameShape(QFrame::NoFrame);
		QVBoxLayout *racine = new QVBoxLayout(this);
		racine->setContentsMargins(0, 0, 0, 0);
		racine->addWidget(defilement);
	}
};

extern "C" void fracas_panneau_ouvrir(obs_source_t *filtre)
{
	static QHash<obs_source_t *, QPointer<Panneau>> ouverts;
	QPointer<Panneau> p = ouverts.value(filtre);
	if (!p) {
		p = new Panneau(filtre, QApplication::activeWindow());
		ouverts.insert(filtre, p);
	}
	p->show();
	p->raise();
	p->activateWindow();
}

// Le bouton porte, en caractères invisibles après son texte, l'adresse du filtre auquel il appartient : c'est le seul moyen
// de le savoir au moment où OBS l'affiche.
static const QChar MARQUE(0x2060);
static const QChar BIT0(0x200B);
static const QChar BIT1(0x200C);

static obs_source_t *filtre_du_bouton(const QString &texte)
{
	qsizetype debut = texte.indexOf(MARQUE);
	if (debut < 0 || texte.size() != debut + 65)
		return nullptr;
	quint64 v = 0;
	for (qsizetype k = debut + 1; k < texte.size(); k++) {
		if (texte[k] != BIT0 && texte[k] != BIT1)
			return nullptr;
		v = (v << 1) | (texte[k] == BIT1 ? 1u : 0u);
	}
	return reinterpret_cast<obs_source_t *>(static_cast<quintptr>(v));
}

static void greffer(QPointer<QPushButton> bouton, obs_source_t *filtre)
{
	if (!bouton)
		return;
	QWidget *parent = bouton->parentWidget();
	QFormLayout *form = parent ? qobject_cast<QFormLayout *>(parent->layout()) : nullptr;
	int rang = -1;
	QFormLayout::ItemRole role = QFormLayout::FieldRole;
	if (form)
		form->getWidgetPosition(bouton, &rang, &role);
	if (rang < 0) {
		bouton->show(); // pas la fenêtre attendue : on garde le bouton
		return;
	}
	QFormLayout::TakeRowResult pris = form->takeRow(rang);
	delete pris.labelItem;
	delete pris.fieldItem;
	// même mise en page que les autres réglages d'OBS : le titre à gauche, le contenu dans la colonne de droite
	QLabel *titre = new QLabel(QString::fromUtf8(obs_module_text("Effets.Titre")), parent);
	form->insertRow(rang, titre, new ListeEffets(filtre, parent));
}

class Greffeur : public QObject {
protected:
	bool eventFilter(QObject *o, QEvent *ev) override
	{
		if (ev->type() == QEvent::Show) {
			QPushButton *b = qobject_cast<QPushButton *>(o);
			obs_source_t *filtre = b ? filtre_du_bouton(b->text()) : nullptr;
			if (filtre) {
				b->hide();
				QPointer<QPushButton> garde(b);
				QTimer::singleShot(0, this, [garde, filtre]() { greffer(garde, filtre); });
			}
		}
		return QObject::eventFilter(o, ev);
	}
};

static Greffeur *greffeur = nullptr;

extern "C" char *fracas_panneau_texte_bouton(obs_source_t *filtre)
{
	QString texte = QString::fromUtf8(obs_module_text("Effets.Ouvrir"));
	if (!greffeur) // pas d'interface (ou pas encore) : un bouton ordinaire, qui ouvre la liste dans sa fenêtre
		return bstrdup(texte.toUtf8().constData());
	texte += MARQUE;
	quint64 v = static_cast<quint64>(reinterpret_cast<quintptr>(filtre));
	for (int k = 63; k >= 0; k--)
		texte += ((v >> k) & 1) ? BIT1 : BIT0;
	return bstrdup(texte.toUtf8().constData());
}

// Appelé au chargement du plugin, sur le fil de l'interface. Fait ici plutôt qu'au premier affichage des propriétés : un
// outil de télécommande peut les demander depuis un autre fil, où Qt refuserait d'installer le filtre d'événements.
extern "C" void fracas_panneau_debut(void)
{
	if (!greffeur && qApp) {
		greffeur = new Greffeur;
		qApp->installEventFilter(greffeur);
	}
}

extern "C" void fracas_panneau_fin(void)
{
	delete greffeur;
	greffeur = nullptr;
}
