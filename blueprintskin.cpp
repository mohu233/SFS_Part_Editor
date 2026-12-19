#include "blueprintskin.h"
#include "blueprintcatalog.h"
#include "nativepartrenderer.h"
#include <QComboBox>
#include <QFile>
#include <QFormLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QUrl>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
using Json = QJsonObject;
using Array = QJsonArray;

Json load(const QString &name)
{
    QFile file(":/sfs-editor/" + name);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

const Json &metadata()
{
    static const auto data = load("blueprint-skins.json");
    return data;
}

Json asset(const QString &group, const QString &id)
{
    static const auto assets = load("catalog.json");
    for (const auto &v : assets.value(group).toArray())
        if (v.toObject().value("id") == id && !v.toObject().value("images").toArray().isEmpty())
            return v.toObject();
    return {};
}

Json skinOf(const Json &part)
{
    const auto text = part.value("T");
    if (!(text.isNull() || text.isUndefined() || text.isObject())) return {};
    return metadata().value("parts").toObject().value(part.value("n").toString()).toObject();
}

struct Slot {
    QString field, initial, fallback, value, id;
    bool changed() const { return value != initial; }
    Slot(const Json &skin, const Json &part, const QString &kind) {
        const auto def = skin.value("slots").toObject().value(kind).toObject();
        field = def.value("key").toString();
        initial = def.value("reset").toString();
        fallback = def.value("default").toString();
        value = part.value("T").toObject().value(field).toString(initial);
        if ((value == "_" || value.isEmpty()) && (initial == "_" || initial.isEmpty())) value = initial;
        id = changed() ? value : fallback;
    }
};

QPainterPath clipPath(const Array &stations, const Array &intervals)
{
    QPainterPath clip;
    if (stations.size()!=intervals.size() || stations.isEmpty()) return clip;
    for (int pass=0; pass<2; ++pass) {
        for (int j=0; j<stations.size(); ++j) {
            const int i = pass ? stations.size()-1-j : j;
            const auto point = stations[i].toObject();
            const double x = (intervals[i].toArray().at(pass).toDouble()-.5)*point.value("width").toDouble();
            const double y = point.value("y").toDouble();
            if (pass || j) clip.lineTo(x,y);
            else clip.moveTo(x,y);
        }
    }
    clip.closeSubpath();
    return clip;
}

bool prepareLayer(const Json &mesh, const Slot &color, const Slot &shape, BlueprintLook::Layer &layer)
{
    const auto t = mesh.value("transform").toArray();
    if (t.size() == 6)
        layer.transform = QTransform(t[0].toDouble(), t[1].toDouble(), t[2].toDouble(), t[3].toDouble(),
                                     t[4].toDouble(), t[5].toDouble());
    if (!layer.transform.isInvertible()) return false;
    const auto polygon = mesh.value("polygon").toArray();
    if (!polygon.isEmpty()) {
        const auto fill = mesh.value("fill").toString();
        layer.fill = QColor(fill.left(7));
        if (fill.size()==9) layer.fill.setAlpha(fill.right(2).toInt(nullptr,16));
        QPolygonF points;
        for (const auto &value : polygon) {
            const auto pair = value.toArray();
            points.append({pair.at(0).toDouble(),pair.at(1).toDouble()});
        }
        layer.path.addPolygon(points);
        layer.path.closeSubpath();
        return layer.fill.isValid() && points.size() >= 3;
    }
    const bool recolor = color.changed() && mesh.value("paintColor").toBool(true);
    const bool reshape = shape.changed() && mesh.value("paintShape").toBool(true);
    const auto colorId = recolor ? color.id : mesh.value("color").toString();
    const auto shapeId = reshape ? shape.id : mesh.value("shape").toString();
    const auto shapeMeta = asset("shapes",shapeId);
    auto shadow = reshape ? QString() : mesh.value("shadow").toString();
    if (shadow.isEmpty() || shadow=="auto") shadow = shapeMeta.value("shadow").toString();
    if (shapeMeta.isEmpty() || asset("colors",colorId).isEmpty() || asset("shadows",shadow).isEmpty())
        return false;
    const auto stations = mesh.value("stations").toArray();
    if (stations.size()<2) return false;
    double low=stations.first().toObject().value("y").toDouble(), high=low, maximumWidth=0;
    for (const auto &s : stations) {
        const auto station=s.toObject();
        const auto width=station.value("width").toDouble(-1), y=station.value("y").toDouble();
        if (width < 0 || !std::isfinite(width) || !std::isfinite(y)) return false;
        maximumWidth=qMax(maximumWidth,width);
        low=qMin(low,y);
        high=qMax(high,y);
    }
    if (high<=low || maximumWidth<=0) return false;
    const double span=qMax(maximumWidth,high-low);
    if (!std::isfinite(span) || span<=0 || span>10000) return false;
    layer.density = qMin(96.,960./span);
    layer.opacity = std::clamp(mesh.value("opacity").toDouble(1),0.,1.);
    layer.path = clipPath(stations,mesh.value("clip").toArray());
    Json material{{"color",colorId},{"shape",shapeId},{"shadow",shadow},
                  {"tint",mesh.value("tint")},{"intensity",mesh.value("intensity")}};
    Json part{{"profile",stations},{"material",material},{"nominalWidth",mesh.value("nominalWidth")},
              {"depthMultiplier",mesh.value("depthMultiplier")},{"id","skin"}};
    layer.project = {{"version",2},{"parts",Array{part}}};
    return true;
}

void addPanel(BlueprintLook &look, const Json &part, double height, bool interior)
{
    const auto orientation = part.value("o").toObject();
    const auto angle = qDegreesToRadians(orientation.value("z").toDouble());
    const int x = (std::cos(angle)-std::sin(angle))*orientation.value("x").toDouble(1)>0 ? 1 : -1;
    const int y = (std::cos(angle)+std::sin(angle))*orientation.value("y").toDouble(1)<0 ? -1 : 1;
    const auto raised = height>.7 ? height : 0;
    auto face = [&](const QPolygonF &poly, QColor fill, bool arrow=false) {
        BlueprintLook::Layer layer;
        if (interior && height>1 && !arrow) fill.setAlpha(166);
        layer.fill = fill;
        layer.path.addPolygon(poly);
        layer.path.closeSubpath();
        layer.transform = arrow ? QTransform::fromTranslate(0,raised) : QTransform(x,0,0,y,0,raised+.25*(1-y));
        look.foreground.append(layer);
    };
    face({{-.225,.075},{.225,.075},{.225,.425},{-.225,.425}},QColor("#dbdbdb"));
    face({{-.3,0},{-.225,.075},{-.225,.425},{-.3,.5}},QColor("#f5f5f5"));
    face({{.225,.075},{.3,0},{.3,.5},{.225,.425}},QColor("#acacac"));
    face({{-.225,.425},{.225,.425},{.3,.5},{-.3,.5}},QColor("#e9e9e9"));
    face({{-.3,0},{.3,0},{.225,.075},{-.225,.075}},QColor("#b8b8b8"));
    face({{-.15,.15},{.15,.15},{0,.35}},QColor("#b8b8b8"),true);
}

void adjustFairing(Json &mesh, const Json &nominal, const Json &numbers)
{
    const auto original = nominal.value("height").toDouble();
    if (original<=0) return;
    const auto role = mesh.value("role").toString();
    auto pos = [&](const QString &name) {
        const auto n=numbers.value(name).toDouble();
        return n>0 ? n : nominal.value(name).toDouble();
    };
    const auto a=pos("width_a"), b=pos("width_b"), h=pos("height");
    if (role=="rim" || role=="support") {
        Array polygon;
        for (const auto &v : mesh.value("polygon").toArray()) {
            const auto p=v.toArray();
            const double x=p.at(0).toDouble(), y=p.at(1).toDouble();
            const double t=role=="support" ? 0 : std::clamp(y/original,0.,1.);
            const double shift=((a-nominal.value("width_a").toDouble())*(1-t)+(b-nominal.value("width_b").toDouble())*t)*.5;
            polygon.append(Array{x+((x>0)-(x<0))*shift,y+t*(h-original)});
        }
        if (!polygon.isEmpty()) mesh.insert("polygon",polygon);
    } else if (mesh.value("stations").toArray().size()==2) {
        mesh.insert("stations",Array{Json{{"y",0},{"width",a+.4}},Json{{"y",h},{"width",b+.4}}});
    }
}
}

BlueprintLook BlueprintLook::prepare(const Json &part, const Json &entry, const BlueprintArtwork &art,
                                      bool interior, const BlueprintInterstages::Geometry *geometry)
{
    BlueprintLook look;
    const auto id = part.value("n").toString();
    look.thumbnail = art.picture(entry,id);
    const bool shell = id=="Fairing" || id=="Fairing Cone" || id=="Fairing Cone Round";
    const bool inside = shell && interior;
    look.hideThumbnail = inside || (shell && look.thumbnail.native);
    if ((look.thumbnail.custom && !inside) || entry.isEmpty()) return look;
    const Json skin=skinOf(part);
    if (skin.isEmpty()) return look;
    const Slot color(skin,part,"color"), shape(skin,part,"shape");
    const auto nominal=entry.value("defaults").toObject().value("N").toObject();
    const auto n=part.value("N").toObject(), flags=part.value("B").toObject();
    const auto number=[&](const QString &key) { return n.value(key).toDouble(nominal.value(key).toDouble()); };
    const double height=geometry ? geometry->height : number("height");
    const double width=number("width");
    const bool separator=id=="Separator" || id=="Separator New";
    const bool extended=separator && height>0 && !(id=="Separator New" && flags.value("truss_interstage").toBool());
    if (!inside && !extended && !(shell && (look.thumbnail.image.isNull() || look.thumbnail.native))
        && !color.changed() && !shape.changed()) return look;
    if (extended && height<=.7 && look.thumbnail.native && color.id==color.fallback && shape.id==shape.fallback
        && std::abs(width-nominal.value("width").toDouble())<1e-6) look.ringWidth=width;
    const auto key=entry.value("key").toString();
    auto meshes=skin.value(inside?"interiorVariants":"variants").toObject().value(key).toArray();
    if (meshes.isEmpty() && !inside) meshes=skin.value("meshes").toArray();
    if (meshes.isEmpty()) return look;
    if (extended) {
        const auto end=geometry ? geometry->bottomWidth : number("width_b");
        meshes.append(Json{{"color","Color_White"},{"shape","Interstage"},{"shadow","Smooth"},
                            {"foreground",true},{"tint",interior && height>1 ? "#ffffffa7" : "#ffffff"},
                            {"transform",Array{1,0,0,1,0,.5}},
                            {"stations",Array{Json{{"y",0},{"width",width}},Json{{"y",height},{"width",end>0?end:width}}}}});
    }
    for (const auto &v : std::as_const(meshes)) {
        auto mesh=v.toObject();
        if (id=="Fairing") {
            if (mesh.value("role")=="support" && (flags.value("occupied_a").toBool() || height<=.3)) continue;
            adjustFairing(mesh,nominal,n);
        }
        auto profile=mesh.value("stations").toArray();
        if (id=="Fuel Tank" && profile.size()==2) {
            auto first=profile[0].toObject(), last=profile[1].toObject();
            if (n.value("width_a").isDouble()) first.insert("width",std::abs(number("width_a")));
            if (n.value("width_b").isDouble()) last.insert("width",std::abs(number("width_b")));
            if (n.value("height").toDouble()>0) last.insert("y",first.value("y").toDouble()+height);
            mesh.insert("stations",Array{first,last});
        } else if (separator && width>0 && mesh.value("shape")=="Interstage Full") {
            for (int i=0;i<profile.size();++i) {
                auto station=profile[i].toObject();
                station.insert("width",width);
                profile[i]=station;
            }
            mesh.insert("stations",profile);
        }
        Layer layer;
        if (!prepareLayer(mesh,color,shape,layer)) {
            look.layers.clear(); look.foreground.clear(); return look;
        }
        (mesh.value("foreground").toBool()?look.foreground:look.layers).append(layer);
    }
    if (extended && !look.ringWidth && color.id=="Color_White") addPanel(look,part,height,interior);
    return look;
}

bool BlueprintLook::draw(QPainter &painter, const QSizeF &size, const QPointF &pivot, bool front) const
{
    const auto &set=front ? foreground : layers;
    const bool image=!front && !hideThumbnail && !thumbnail.image.isNull() && (set.isEmpty() || ringWidth>0);
    if (set.isEmpty() && !image) return false;
    painter.save();
    const QRectF bounds(-size.width()*pivot.x(),-size.height()*pivot.y(),size.width(),size.height());
    painter.setClipRect(QRectF(bounds.x(),-bounds.bottom(),size.width(),size.height()),Qt::IntersectClip);
    for (const auto &layer : set) {
        painter.save();
        painter.setTransform(layer.transform,true);
        painter.setOpacity(painter.opacity()*layer.opacity);
        if (layer.fill.isValid())
            painter.fillPath(layer.path,layer.fill);
        else {
            if (!layer.path.isEmpty()) painter.setClipPath(layer.path,Qt::IntersectClip);
            NativePartRenderer::paint(painter,layer.project,layer.density);
        }
        painter.restore();
    }
    if (image) {
        painter.scale(1,-1);
        painter.drawImage(ringWidth>0?QRectF(-ringWidth/2,-.5,ringWidth,.5):bounds,thumbnail.image);
    }
    painter.restore();
    return true;
}

BlueprintSkinPanel::BlueprintSkinPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName("blueprintSkinPanel");
    auto *layout=new QFormLayout(this);
    layout->setContentsMargins(0,0,0,0);
    color=new QComboBox;
    shape=new QComboBox;
    color->setObjectName("blueprintSkinColor");
    shape->setObjectName("blueprintSkinShape");
    for (auto *menu : {color,shape}) {
        menu->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        menu->setMinimumContentsLength(8);
        menu->setIconSize({30,22});
        connect(menu,&QComboBox::currentIndexChanged,this,[this,menu](int index) {
            if (index>=0)
                emit edited({{menu->property("field").toString(),menu->itemData(index).toString()}});
        });
    }
    layout->addRow(tr("颜色"),color);
    layout->addRow(tr("形状"),shape);
    shadow=new QLabel;
    layout->addRow(tr("阴影"),shadow);
    note=new QLabel;
    note->setWordWrap(true);
    layout->addRow(note);
    reset=new QPushButton(tr("恢复默认贴图"));
    reset->setObjectName("blueprintSkinReset");
    layout->addRow(reset);
    connect(reset,&QPushButton::clicked,this,[this]{const auto changes=defaults; emit edited(changes);});
}

bool BlueprintSkinPanel::handles(const QString &field) const
{
    return !isHidden() && !field.isEmpty()
        && (color->property("field").toString() == field || shape->property("field").toString() == field);
}

void BlueprintSkinPanel::display(const Json &part, const BlueprintArtwork &art)
{
    const auto skin=skinOf(part), entry=BlueprintCatalog::entryFor(part);
    setVisible(!skin.isEmpty() && !entry.isEmpty());
    if (skin.isEmpty() || entry.isEmpty()) return;
    defaults={};
    auto *form=static_cast<QFormLayout *>(layout());
    auto setup=[&](QComboBox *menu,const QString &kind) {
        const Slot slot(skin,part,kind);
        const auto info=skin.value("slots").toObject().value(kind).toObject();
        const auto tag=info.value("tag").toString(skin.value("tag").toString());
        const QSignalBlocker block(menu);
        menu->clear();
        form->setRowVisible(menu,!slot.field.isEmpty());
        menu->setProperty("field",slot.field);
        if (slot.field.isEmpty()) return;
        const auto add=[&](const QString &label,const QString &id,const QString &texture) {
            const auto path=asset(kind+"s",texture).value("images").toArray().at(0).toObject().value("url").toString();
            QIcon icon;
            if (!path.isEmpty()) icon=QIcon(":/sfs-editor/"+QUrl::fromPercentEncoding(path.toUtf8()));
            menu->addItem(icon,label,id);
        };
        add(tr("默认 · %1").arg(slot.fallback),slot.initial,slot.fallback);
        for (const auto &v : metadata().value(kind+"s").toArray()) {
            const auto option=v.toObject();
            const auto id=option.value("id").toString();
            if (id!=slot.initial && option.value("tags").toArray().contains(tag))
                add(option.value("label").toString(id)+(option.value("redstone").toBool()?tr(" · 扩展"):QString()),id,id);
        }
        if (menu->findData(slot.value)<0) add(tr("存档贴图 · %1").arg(slot.value),slot.value,slot.value);
        menu->setCurrentIndex(menu->findData(slot.value));
        if (slot.changed()) defaults.insert(slot.field,slot.initial);
    };
    setup(color,"color");
    setup(shape,"shape");
    const Slot style(skin,part,"shape");
    form->setRowVisible(shadow,!style.field.isEmpty());
    auto linked=asset("shapes",style.id).value("shadow").toString();
    for (const auto &v : metadata().value("shapes").toArray())
        if (v.toObject().value("id")==style.id) linked=v.toObject().value("shadow").toString(linked);
    shadow->setText(linked.isEmpty()?tr("跟随形状"):tr("跟随形状 · %1").arg(linked));
    reset->setEnabled(!defaults.isEmpty());
    QString message;
    if (!defaults.isEmpty()) {
        const auto look=BlueprintLook::prepare(part,entry,art,false,nullptr);
        if (look.thumbnail.custom) message=tr("画布使用自定义显示图，贴图设置会写入存档。");
        else if (look.layers.isEmpty()) message=tr("此贴图会写入存档，画布显示零件原版预览。");
    }
    note->setText(message);
    note->setVisible(!message.isEmpty());
}
