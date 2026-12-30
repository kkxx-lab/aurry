#pragma once

#include "ui/common/hidpi_paint.hpp"

#include <QColor>
#include <QIcon>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPixmapCache>
#include <QPointF>
#include <QRectF>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace aurry::ui {

enum class IconId {
    Table, ExternalView, Sheet, Hierarchy, Branch,
    Database, SqlTerminal, TableDiff,
    FolderOpen, Save, Import, Export, Plus, Refresh,
    Search, Command, Sun, Moon, Settings, Close, Check,
    ChevronDown, ChevronUp, ChevronRight, ArrowUp, ArrowDown,
    Edit, Trash, Copy, Pin, Eye, EyeOff,
    Filter, Columns, Sigma, GroupPivot, LinkJoin, Sparkles, Sort, Code,
    Play, PlayAll, Stop, Format, Explain, Sliders,
    ChartBar, ChartLine, ChartScatter, ChartBox,
    Clock, AlertTriangle, Info, UploadCloud, Maximize,
    // v3 additive icons
    LocalImport,    // Offline local file tray + stacked rows (replaces UploadCloud on Welcome)
    SidebarLeft,    // Collapsible left catalog toggle (⌘B)
    SidebarRight,   // Collapsible right inspector toggle (⌘\)
    PanelBottom,    // Bottom chart pane toggle (⌘G)
    ArrowLeftRight, // Swap Left/Right tables in Table Diff
    History,        // Time-travel clock/branch glyph
    MoreHorizontal, // Clean ⋯ overflow menu trigger
    ShieldCheck,    // Long-ID VARCHAR protection badge in Import Wizard
    // v4 additive icons (appended to preserve enum order)
    Key,            // Primary key glyph for Table Diff & schema keys
    ArrowRight,     // Quiet editorial forward arrow (→)
    Flame,          // Execution bottleneck telemetry glyph
    Layers,         // Multi-layer / stacked dataset glyph
    SlidersTune     // Precision tuning fader glyph (options popover)
};

namespace detail {

// 以 24x24 标准化设计网格绘制 Lucide / SF-Symbols 级光学精校矢量图标
inline void drawVectorIcon24(QPainter& p, IconId id, const QColor& color, double strokeWidth) {
    QPen pen(color, strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    auto line = [&](double x1, double y1, double x2, double y2) {
        p.drawLine(QPointF(x1, y1), QPointF(x2, y2));
    };
    auto rrect = [&](double x, double y, double w, double h, double r) {
        p.drawRoundedRect(QRectF(x, y, w, h), r, r);
    };
    auto dot = [&](double cx, double cy, double r = 1.0) {
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QPointF(cx, cy), r, r);
        p.restore();
    };

    switch (id) {
        case IconId::Table:
            rrect(3, 4, 18, 16, 2.2);
            line(3, 9.5, 21, 9.5);
            line(3, 14.8, 21, 14.8);
            line(9.5, 9.5, 9.5, 20);
            break;

        case IconId::ExternalView: {
            rrect(3, 5, 13.5, 14, 2.0);
            line(3, 10, 16.5, 10);
            QPainterPath arrow;
            arrow.moveTo(15.5, 4);
            arrow.lineTo(20.5, 4);
            arrow.lineTo(20.5, 9);
            p.drawPath(arrow);
            line(13.5, 11, 20.5, 4);
            break;
        }

        case IconId::Sheet:
            rrect(4, 3, 16, 18, 2.2);
            line(8, 8, 16, 8);
            line(8, 12, 16, 12);
            line(8, 16, 13, 16);
            break;

        case IconId::Hierarchy:
            rrect(9, 3.2, 6, 4.2, 1.2);
            rrect(3.2, 16.2, 5.4, 4.2, 1.2);
            rrect(15.4, 16.2, 5.4, 4.2, 1.2);
            line(12, 7.4, 12, 12);
            line(5.9, 12, 18.1, 12);
            line(5.9, 12, 5.9, 16.2);
            line(18.1, 12, 18.1, 16.2);
            break;

        case IconId::Branch:
            p.drawEllipse(QPointF(7, 6), 2.3, 2.3);
            p.drawEllipse(QPointF(7, 18), 2.3, 2.3);
            p.drawEllipse(QPointF(17, 9), 2.3, 2.3);
            line(7, 8.3, 7, 15.7);
            {
                QPainterPath curve;
                curve.moveTo(17, 11.3);
                curve.cubicTo(17, 15.5, 12.5, 16.2, 9.3, 17.2);
                p.drawPath(curve);
            }
            break;

        case IconId::Database:
            p.drawEllipse(QRectF(4.5, 3.5, 15, 4.6));
            line(4.5, 5.8, 4.5, 18.2);
            line(19.5, 5.8, 19.5, 18.2);
            {
                QPainterPath mid;
                mid.moveTo(4.5, 12);
                mid.cubicTo(4.5, 15.0, 19.5, 15.0, 19.5, 12);
                p.drawPath(mid);
                QPainterPath bot;
                bot.moveTo(4.5, 18.2);
                bot.cubicTo(4.5, 21.2, 19.5, 21.2, 19.5, 18.2);
                p.drawPath(bot);
            }
            break;

        case IconId::SqlTerminal:
            rrect(3, 4, 18, 16, 2.4);
            {
                QPainterPath chev;
                chev.moveTo(7.2, 9.2);
                chev.lineTo(10.5, 12);
                chev.lineTo(7.2, 14.8);
                p.drawPath(chev);
            }
            line(12.2, 15, 16.8, 15);
            break;

        case IconId::TableDiff:
            rrect(3, 4.5, 7.6, 15, 1.8);
            rrect(13.4, 4.5, 7.6, 15, 1.8);
            line(5.2, 9, 8.4, 9);
            line(5.2, 13, 8.4, 13);
            line(15.6, 9, 18.8, 9);
            line(17.2, 7.4, 17.2, 10.6);
            line(15.6, 14.5, 18.8, 14.5);
            break;

        case IconId::FolderOpen: {
            QPainterPath fp;
            fp.moveTo(3, 7.2);
            fp.lineTo(3, 18.2);
            fp.quadTo(3, 19.5, 4.4, 19.5);
            fp.lineTo(19.2, 19.5);
            fp.quadTo(20.6, 19.5, 21, 18.0);
            fp.lineTo(21.4, 11.2);
            fp.quadTo(21.5, 10, 20.2, 10);
            fp.lineTo(6.2, 10);
            fp.lineTo(4.0, 18.5);
            p.drawPath(fp);
            QPainterPath top;
            top.moveTo(3, 7.2);
            top.quadTo(3, 5.5, 4.5, 5.5);
            top.lineTo(9.0, 5.5);
            top.lineTo(11.0, 7.6);
            top.lineTo(18.5, 7.6);
            top.quadTo(19.5, 7.6, 19.5, 9.5);
            p.drawPath(top);
            break;
        }

        case IconId::Save: {
            QPainterPath sp;
            sp.moveTo(4.2, 4.2);
            sp.lineTo(16.4, 4.2);
            sp.lineTo(19.8, 7.6);
            sp.lineTo(19.8, 19.8);
            sp.lineTo(4.2, 19.8);
            sp.closeSubpath();
            p.drawPath(sp);
            rrect(7.5, 4.2, 7.4, 4.8, 0.8);
            rrect(7.2, 13.2, 9.6, 6.6, 0.8);
            break;
        }

        case IconId::Import:
            line(12, 3.8, 12, 14.8);
            {
                QPainterPath ar;
                ar.moveTo(8.2, 11.2);
                ar.lineTo(12, 15.0);
                ar.lineTo(15.8, 11.2);
                p.drawPath(ar);
                QPainterPath tray;
                tray.moveTo(4, 15.5);
                tray.lineTo(4, 18.6);
                tray.quadTo(4, 20, 5.5, 20);
                tray.lineTo(18.5, 20);
                tray.quadTo(20, 20, 20, 18.6);
                tray.lineTo(20, 15.5);
                p.drawPath(tray);
            }
            break;

        case IconId::Export:
            line(12, 14.8, 12, 3.8);
            {
                QPainterPath ar;
                ar.moveTo(8.2, 7.6);
                ar.lineTo(12, 3.8);
                ar.lineTo(15.8, 7.6);
                p.drawPath(ar);
                QPainterPath tray;
                tray.moveTo(4, 15.5);
                tray.lineTo(4, 18.6);
                tray.quadTo(4, 20, 5.5, 20);
                tray.lineTo(18.5, 20);
                tray.quadTo(20, 20, 20, 18.6);
                tray.lineTo(20, 15.5);
                p.drawPath(tray);
            }
            break;

        case IconId::Plus:
            line(12, 5.2, 12, 18.8);
            line(5.2, 12, 18.8, 12);
            break;

        case IconId::Refresh: {
            QPainterPath arc1;
            arc1.arcMoveTo(QRectF(4.5, 4.5, 15, 15), 25);
            arc1.arcTo(QRectF(4.5, 4.5, 15, 15), 25, 285);
            p.drawPath(arc1);
            QPainterPath tip;
            tip.moveTo(19.6, 5.2);
            tip.lineTo(19.6, 9.5);
            tip.lineTo(15.3, 9.5);
            p.drawPath(tip);
            break;
        }

        case IconId::Search:
            p.drawEllipse(QPointF(10.8, 10.8), 6.2, 6.2);
            line(15.4, 15.4, 20.2, 20.2);
            break;

        case IconId::Command:
            rrect(4.2, 4.2, 4.6, 4.6, 2.3);
            rrect(15.2, 4.2, 4.6, 4.6, 2.3);
            rrect(4.2, 15.2, 4.6, 4.6, 2.3);
            rrect(15.2, 15.2, 4.6, 4.6, 2.3);
            line(8.8, 8.8, 15.2, 8.8);
            line(8.8, 15.2, 15.2, 15.2);
            line(8.8, 8.8, 8.8, 15.2);
            line(15.2, 8.8, 15.2, 15.2);
            break;

        case IconId::Sun:
            p.drawEllipse(QPointF(12, 12), 4.0, 4.0);
            line(12, 3.0, 12, 5.2);
            line(12, 18.8, 12, 21.0);
            line(3.0, 12, 5.2, 12);
            line(18.8, 12, 21.0, 12);
            line(5.6, 5.6, 7.2, 7.2);
            line(16.8, 16.8, 18.4, 18.4);
            line(18.4, 5.6, 16.8, 7.2);
            line(7.2, 16.8, 5.6, 18.4);
            break;

        case IconId::Moon: {
            QPainterPath mp;
            mp.moveTo(19.8, 14.5);
            mp.cubicTo(17.8, 15.6, 14.5, 15.2, 12.1, 12.8);
            mp.cubicTo(9.7, 10.4, 9.2, 7.0, 10.4, 4.8);
            mp.cubicTo(6.6, 5.4, 4.2, 8.8, 4.6, 12.8);
            mp.cubicTo(5.0, 17.0, 8.6, 20.0, 12.8, 19.8);
            mp.cubicTo(16.2, 19.6, 18.9, 17.4, 19.8, 14.5);
            mp.closeSubpath();
            p.drawPath(mp);
            break;
        }

        case IconId::Settings:
            p.drawEllipse(QPointF(12, 12), 3.0, 3.0);
            p.drawEllipse(QPointF(12, 12), 7.2, 7.2);
            line(12, 2.8, 12, 4.8);
            line(12, 19.2, 12, 21.2);
            line(2.8, 12, 4.8, 12);
            line(19.2, 12, 21.2, 12);
            break;

        case IconId::Close:
            line(6.2, 6.2, 17.8, 17.8);
            line(17.8, 6.2, 6.2, 17.8);
            break;

        case IconId::Check: {
            QPainterPath ck;
            ck.moveTo(5.0, 12.6);
            ck.lineTo(9.8, 17.4);
            ck.lineTo(19.2, 6.8);
            p.drawPath(ck);
            break;
        }

        case IconId::ChevronDown: {
            QPainterPath ch;
            ch.moveTo(6.5, 9.2);
            ch.lineTo(12, 14.8);
            ch.lineTo(17.5, 9.2);
            p.drawPath(ch);
            break;
        }

        case IconId::ChevronUp: {
            QPainterPath ch;
            ch.moveTo(6.5, 14.8);
            ch.lineTo(12, 9.2);
            ch.lineTo(17.5, 14.8);
            p.drawPath(ch);
            break;
        }

        case IconId::ChevronRight: {
            QPainterPath ch;
            ch.moveTo(9.2, 6.5);
            ch.lineTo(14.8, 12);
            ch.lineTo(9.2, 17.5);
            p.drawPath(ch);
            break;
        }

        case IconId::ArrowUp:
            line(12, 18.8, 12, 5.2);
            {
                QPainterPath ar;
                ar.moveTo(6.8, 10.4);
                ar.lineTo(12, 5.2);
                ar.lineTo(17.2, 10.4);
                p.drawPath(ar);
            }
            break;

        case IconId::ArrowDown:
            line(12, 5.2, 12, 18.8);
            {
                QPainterPath ar;
                ar.moveTo(6.8, 13.6);
                ar.lineTo(12, 18.8);
                ar.lineTo(17.2, 13.6);
                p.drawPath(ar);
            }
            break;

        case IconId::Edit: {
            QPainterPath ep;
            ep.moveTo(15.2, 4.6);
            ep.lineTo(19.4, 8.8);
            ep.lineTo(9.0, 19.2);
            ep.lineTo(4.4, 19.6);
            ep.lineTo(4.8, 15.0);
            ep.closeSubpath();
            p.drawPath(ep);
            line(13.0, 6.8, 17.2, 11.0);
            break;
        }

        case IconId::Trash:
            line(4.5, 6.5, 19.5, 6.5);
            line(9.2, 4.0, 14.8, 4.0);
            {
                QPainterPath tp;
                tp.moveTo(6.4, 6.5);
                tp.lineTo(7.3, 18.8);
                tp.quadTo(7.4, 20.0, 8.8, 20.0);
                tp.lineTo(15.2, 20.0);
                tp.quadTo(16.6, 20.0, 16.7, 18.8);
                tp.lineTo(17.6, 6.5);
                p.drawPath(tp);
            }
            line(10.2, 10.2, 10.2, 16.2);
            line(13.8, 10.2, 13.8, 16.2);
            break;

        case IconId::Copy:
            rrect(8.6, 8.6, 11.2, 11.2, 2.0);
            {
                QPainterPath back;
                back.moveTo(6.2, 15.4);
                back.lineTo(5.6, 15.4);
                back.quadTo(4.2, 15.4, 4.2, 14.0);
                back.lineTo(4.2, 5.6);
                back.quadTo(4.2, 4.2, 5.6, 4.2);
                back.lineTo(14.0, 4.2);
                back.quadTo(15.4, 4.2, 15.4, 5.6);
                back.lineTo(15.4, 6.2);
                p.drawPath(back);
            }
            break;

        case IconId::Pin: {
            QPainterPath pp;
            pp.moveTo(14.2, 4.2);
            pp.lineTo(19.8, 9.8);
            pp.lineTo(17.2, 12.0);
            pp.lineTo(14.8, 10.8);
            pp.lineTo(11.6, 14.0);
            pp.lineTo(12.6, 16.6);
            pp.lineTo(7.4, 11.4);
            pp.lineTo(10.0, 12.4);
            pp.lineTo(13.2, 9.2);
            pp.lineTo(12.0, 6.8);
            pp.closeSubpath();
            p.drawPath(pp);
            line(9.5, 14.5, 4.4, 19.6);
            break;
        }

        case IconId::Eye: {
            QPainterPath ep;
            ep.moveTo(2.8, 12);
            ep.cubicTo(6.0, 6.2, 18.0, 6.2, 21.2, 12);
            ep.cubicTo(18.0, 17.8, 6.0, 17.8, 2.8, 12);
            p.drawPath(ep);
            p.drawEllipse(QPointF(12, 12), 2.8, 2.8);
            break;
        }

        case IconId::EyeOff: {
            QPainterPath ep;
            ep.moveTo(3.2, 12);
            ep.cubicTo(6.2, 6.8, 17.8, 6.8, 20.8, 12);
            ep.cubicTo(17.8, 17.2, 6.2, 17.2, 3.2, 12);
            p.drawPath(ep);
            line(4.2, 4.2, 19.8, 19.8);
            break;
        }

        case IconId::Filter: {
            QPainterPath fp;
            fp.moveTo(3.6, 5.2);
            fp.lineTo(20.4, 5.2);
            fp.lineTo(14.0, 12.6);
            fp.lineTo(14.0, 18.6);
            fp.lineTo(10.0, 16.6);
            fp.lineTo(10.0, 12.6);
            fp.closeSubpath();
            p.drawPath(fp);
            break;
        }

        case IconId::Columns:
            rrect(3.5, 4.5, 17, 15, 2.2);
            line(9.2, 4.5, 9.2, 19.5);
            line(14.8, 4.5, 14.8, 19.5);
            break;

        case IconId::Sigma: {
            QPainterPath sp;
            sp.moveTo(18.2, 5.2);
            sp.lineTo(6.2, 5.2);
            sp.lineTo(13.0, 12.0);
            sp.lineTo(6.2, 18.8);
            sp.lineTo(18.2, 18.8);
            p.drawPath(sp);
            break;
        }

        case IconId::GroupPivot:
            rrect(3.5, 4.0, 6.8, 6.8, 1.5);
            rrect(13.7, 4.0, 6.8, 6.8, 1.5);
            rrect(3.5, 13.8, 6.8, 6.2, 1.5);
            {
                QPainterPath ar;
                ar.moveTo(14.2, 16.8);
                ar.lineTo(19.6, 16.8);
                ar.moveTo(17.4, 14.6);
                ar.lineTo(19.8, 16.8);
                ar.lineTo(17.4, 19.0);
                p.drawPath(ar);
            }
            break;

        case IconId::LinkJoin:
            p.drawEllipse(QPointF(9.2, 12), 5.6, 5.6);
            p.drawEllipse(QPointF(14.8, 12), 5.6, 5.6);
            break;

        case IconId::Sparkles: {
            QPainterPath sp;
            sp.moveTo(12, 3.4);
            sp.quadTo(12.8, 11.2, 20.6, 12);
            sp.quadTo(12.8, 12.8, 12, 20.6);
            sp.quadTo(11.2, 12.8, 3.4, 12);
            sp.quadTo(11.2, 11.2, 12, 3.4);
            p.drawPath(sp);
            dot(18.4, 5.6, 1.1);
            dot(5.8, 18.2, 0.9);
            break;
        }

        case IconId::Sort:
            line(7.5, 5.0, 7.5, 19.0);
            {
                QPainterPath up;
                up.moveTo(4.6, 8.0);
                up.lineTo(7.5, 5.0);
                up.lineTo(10.4, 8.0);
                p.drawPath(up);
            }
            line(16.5, 19.0, 16.5, 5.0);
            {
                QPainterPath dn;
                dn.moveTo(13.6, 16.0);
                dn.lineTo(16.5, 19.0);
                dn.lineTo(19.4, 16.0);
                p.drawPath(dn);
            }
            break;

        case IconId::Code: {
            QPainterPath l;
            l.moveTo(8.2, 7.5);
            l.lineTo(3.8, 12.0);
            l.lineTo(8.2, 16.5);
            p.drawPath(l);
            QPainterPath r;
            r.moveTo(15.8, 7.5);
            r.lineTo(20.2, 12.0);
            r.lineTo(15.8, 16.5);
            p.drawPath(r);
            line(13.5, 5.8, 10.5, 18.2);
            break;
        }

        case IconId::Play: {
            QPainterPath pl;
            pl.moveTo(7.2, 5.2);
            pl.lineTo(18.6, 12.0);
            pl.lineTo(7.2, 18.8);
            pl.closeSubpath();
            p.drawPath(pl);
            break;
        }

        case IconId::PlayAll: {
            QPainterPath p1;
            p1.moveTo(4.8, 6.2);
            p1.lineTo(12.2, 12.0);
            p1.lineTo(4.8, 17.8);
            p1.closeSubpath();
            p.drawPath(p1);
            QPainterPath p2;
            p2.moveTo(12.4, 6.2);
            p2.lineTo(19.8, 12.0);
            p2.lineTo(12.4, 17.8);
            p2.closeSubpath();
            p.drawPath(p2);
            break;
        }

        case IconId::Stop:
            rrect(6.0, 6.0, 12.0, 12.0, 2.2);
            break;

        case IconId::Format:
            line(4.5, 6.2, 19.5, 6.2);
            line(8.2, 10.2, 19.5, 10.2);
            line(8.2, 14.2, 16.8, 14.2);
            line(4.5, 18.2, 19.5, 18.2);
            break;

        case IconId::Explain:
            p.drawEllipse(QPointF(12, 12), 8.2, 8.2);
            line(12, 12, 16.2, 8.6);
            dot(12, 12, 1.3);
            line(12, 5.5, 12, 7.2);
            break;

        case IconId::Sliders:
            line(4.0, 7.0, 20.0, 7.0);
            line(4.0, 12.0, 20.0, 12.0);
            line(4.0, 17.0, 20.0, 17.0);
            dot(9.0, 7.0, 2.0);
            dot(15.5, 12.0, 2.0);
            dot(10.5, 17.0, 2.0);
            break;

        case IconId::ChartBar:
            line(3.8, 19.5, 20.2, 19.5);
            rrect(5.4, 11.8, 3.2, 7.7, 0.9);
            rrect(10.4, 6.2, 3.2, 13.3, 0.9);
            rrect(15.4, 9.2, 3.2, 10.3, 0.9);
            break;

        case IconId::ChartLine:
            line(3.8, 19.5, 20.2, 19.5);
            line(3.8, 4.5, 3.8, 19.5);
            {
                QPainterPath lp;
                lp.moveTo(6.2, 15.2);
                lp.lineTo(10.2, 10.8);
                lp.lineTo(14.0, 13.0);
                lp.lineTo(19.2, 6.8);
                p.drawPath(lp);
            }
            break;

        case IconId::ChartScatter:
            line(3.8, 19.5, 20.2, 19.5);
            line(3.8, 4.5, 3.8, 19.5);
            dot(8.2, 14.5, 1.6);
            dot(11.4, 9.2, 1.6);
            dot(14.8, 13.2, 1.6);
            dot(18.0, 7.2, 1.6);
            dot(16.6, 16.0, 1.4);
            break;

        case IconId::ChartBox:
            line(8.2, 4.5, 8.2, 8.0);
            rrect(5.6, 8.0, 5.2, 7.6, 1.0);
            line(5.6, 11.8, 10.8, 11.8);
            line(8.2, 15.6, 8.2, 19.5);

            line(16.2, 6.0, 16.2, 9.5);
            rrect(13.6, 9.5, 5.2, 6.8, 1.0);
            line(13.6, 13.2, 18.8, 13.2);
            line(16.2, 16.3, 16.2, 19.5);
            break;

        case IconId::Clock:
            p.drawEllipse(QPointF(12, 12), 8.2, 8.2);
            line(12, 7.2, 12, 12);
            line(12, 12, 15.8, 14.0);
            break;

        case IconId::AlertTriangle: {
            QPainterPath tp;
            tp.moveTo(12, 3.8);
            tp.lineTo(20.6, 19.2);
            tp.lineTo(3.4, 19.2);
            tp.closeSubpath();
            p.drawPath(tp);
            line(12, 9.4, 12, 13.8);
            dot(12, 16.6, 1.0);
            break;
        }

        case IconId::Info:
            p.drawEllipse(QPointF(12, 12), 8.2, 8.2);
            line(12, 11.0, 12, 16.4);
            dot(12, 7.8, 1.05);
            break;

        case IconId::UploadCloud: {
            QPainterPath cl;
            cl.moveTo(7.4, 17.5);
            cl.lineTo(6.6, 17.5);
            cl.cubicTo(4.0, 17.5, 3.2, 15.2, 3.8, 13.0);
            cl.cubicTo(4.3, 11.2, 5.8, 10.4, 7.4, 10.4);
            cl.cubicTo(8.0, 6.8, 11.8, 5.0, 15.0, 6.4);
            cl.cubicTo(17.4, 7.5, 18.4, 9.6, 18.4, 11.2);
            cl.cubicTo(20.4, 11.6, 21.2, 13.6, 20.6, 15.6);
            cl.cubicTo(20.0, 17.0, 18.6, 17.5, 17.0, 17.5);
            cl.lineTo(16.4, 17.5);
            p.drawPath(cl);
            line(12, 19.6, 12, 12.0);
            QPainterPath up;
            up.moveTo(9.2, 14.8);
            up.lineTo(12, 12.0);
            up.lineTo(14.8, 14.8);
            p.drawPath(up);
            break;
        }

        case IconId::Maximize: {
            QPainterPath tl;
            tl.moveTo(4.5, 9.5);
            tl.lineTo(4.5, 4.5);
            tl.lineTo(9.5, 4.5);
            p.drawPath(tl);
            QPainterPath tr;
            tr.moveTo(14.5, 4.5);
            tr.lineTo(19.5, 4.5);
            tr.lineTo(19.5, 9.5);
            p.drawPath(tr);
            QPainterPath bl;
            bl.moveTo(4.5, 14.5);
            bl.lineTo(4.5, 19.5);
            bl.lineTo(9.5, 19.5);
            p.drawPath(bl);
            QPainterPath br;
            br.moveTo(14.5, 19.5);
            br.lineTo(19.5, 19.5);
            br.lineTo(19.5, 14.5);
            p.drawPath(br);
            break;
        }

        case IconId::LocalImport: {
            // 离线本地文件托盘 + 叠层数据行（零云端语义）
            QPainterPath tray;
            tray.moveTo(3.6, 13.8);
            tray.lineTo(3.6, 18.2);
            tray.quadTo(3.6, 20.0, 5.4, 20.0);
            tray.lineTo(18.6, 20.0);
            tray.quadTo(20.4, 20.0, 20.4, 18.2);
            tray.lineTo(20.4, 13.8);
            p.drawPath(tray);

            // 托盘内精致数据表水平切槽
            line(7.4, 16.8, 16.6, 16.8);

            // 顶部离线文档卡入箭
            rrect(7.2, 3.8, 9.6, 6.4, 1.5);
            line(9.6, 6.8, 14.4, 6.8);
            line(12.0, 10.2, 12.0, 14.2);
            QPainterPath ar;
            ar.moveTo(9.6, 12.0);
            ar.lineTo(12.0, 14.4);
            ar.lineTo(14.4, 12.0);
            p.drawPath(ar);
            break;
        }

        case IconId::SidebarLeft:
            rrect(3.2, 4.2, 17.6, 15.6, 2.4);
            line(9.2, 4.2, 9.2, 19.8);
            line(5.4, 8.6, 7.2, 8.6);
            line(5.4, 11.8, 7.2, 11.8);
            break;

        case IconId::SidebarRight:
            rrect(3.2, 4.2, 17.6, 15.6, 2.4);
            line(14.8, 4.2, 14.8, 19.8);
            line(16.8, 8.6, 18.6, 8.6);
            line(16.8, 11.8, 18.6, 11.8);
            break;

        case IconId::PanelBottom:
            rrect(3.2, 4.2, 17.6, 15.6, 2.4);
            line(3.2, 14.2, 20.8, 14.2);
            line(9.2, 17.0, 14.8, 17.0);
            break;

        case IconId::ArrowLeftRight: {
            line(4.5, 8.2, 19.5, 8.2);
            QPainterPath rAr;
            rAr.moveTo(15.8, 4.8);
            rAr.lineTo(19.5, 8.2);
            rAr.lineTo(15.8, 11.6);
            p.drawPath(rAr);

            line(19.5, 15.8, 4.5, 15.8);
            QPainterPath lAr;
            lAr.moveTo(8.2, 12.4);
            lAr.lineTo(4.5, 15.8);
            lAr.lineTo(8.2, 19.2);
            p.drawPath(lAr);
            break;
        }

        case IconId::History: {
            QPainterPath arc;
            arc.arcMoveTo(QRectF(4.2, 4.2, 15.6, 15.6), 145);
            arc.arcTo(QRectF(4.2, 4.2, 15.6, 15.6), 145, -295);
            p.drawPath(arc);
            QPainterPath head;
            head.moveTo(4.2, 5.2);
            head.lineTo(4.2, 9.4);
            head.lineTo(8.4, 9.4);
            p.drawPath(head);
            line(12.0, 7.6, 12.0, 12.2);
            line(12.0, 12.2, 15.4, 14.2);
            break;
        }

        case IconId::MoreHorizontal:
            dot(6.4, 12.0, 1.35);
            dot(12.0, 12.0, 1.35);
            dot(17.6, 12.0, 1.35);
            break;

        case IconId::ShieldCheck: {
            QPainterPath sh;
            sh.moveTo(12.0, 3.2);
            sh.lineTo(19.2, 6.0);
            sh.lineTo(19.2, 11.6);
            sh.cubicTo(19.2, 16.2, 16.1, 19.1, 12.0, 20.8);
            sh.cubicTo(7.9, 19.1, 4.8, 16.2, 4.8, 11.6);
            sh.lineTo(4.8, 6.0);
            sh.closeSubpath();
            p.drawPath(sh);

            QPainterPath ck;
            ck.moveTo(8.6, 12.1);
            ck.lineTo(10.9, 14.4);
            ck.lineTo(15.6, 9.6);
            p.drawPath(ck);
            break;
        }

        case IconId::Key: {
            p.drawEllipse(QPointF(8.2, 15.4), 3.6, 3.6);
            line(10.8, 12.8, 19.4, 4.2);
            line(16.8, 6.8, 19.2, 9.2);
            line(19.0, 4.6, 20.8, 6.4);
            break;
        }

        case IconId::ArrowRight: {
            line(5.2, 12.0, 18.8, 12.0);
            QPainterPath ar;
            ar.moveTo(13.6, 6.8);
            ar.lineTo(18.8, 12.0);
            ar.lineTo(13.6, 17.2);
            p.drawPath(ar);
            break;
        }

        case IconId::Flame: {
            QPainterPath fl;
            fl.moveTo(12.2, 3.6);
            fl.cubicTo(15.6, 6.8, 18.2, 10.0, 18.2, 14.0);
            fl.cubicTo(18.2, 17.7, 15.5, 20.2, 12.0, 20.2);
            fl.cubicTo(8.5, 20.2, 5.8, 17.7, 5.8, 14.0);
            fl.cubicTo(5.8, 11.7, 7.0, 9.6, 8.6, 8.2);
            fl.cubicTo(8.4, 10.1, 9.3, 11.3, 10.4, 11.5);
            fl.cubicTo(10.0, 8.6, 10.7, 5.8, 12.2, 3.6);
            fl.closeSubpath();
            p.drawPath(fl);
            break;
        }

        case IconId::Layers: {
            QPainterPath top;
            top.moveTo(12.0, 3.8);
            top.lineTo(20.2, 8.1);
            top.lineTo(12.0, 12.4);
            top.lineTo(3.8, 8.1);
            top.closeSubpath();
            p.drawPath(top);

            QPainterPath mid;
            mid.moveTo(3.8, 12.2);
            mid.lineTo(12.0, 16.5);
            mid.lineTo(20.2, 12.2);
            p.drawPath(mid);

            QPainterPath bot;
            bot.moveTo(3.8, 16.2);
            bot.lineTo(12.0, 20.5);
            bot.lineTo(20.2, 16.2);
            p.drawPath(bot);
            break;
        }

        case IconId::SlidersTune: {
            // Braun vertical precision fader sliders
            line(6.2, 4.2, 6.2, 7.2);
            p.drawEllipse(QPointF(6.2, 9.2), 2.0, 2.0);
            line(6.2, 11.2, 6.2, 19.8);

            line(12.0, 4.2, 12.0, 13.0);
            p.drawEllipse(QPointF(12.0, 15.0), 2.0, 2.0);
            line(12.0, 17.0, 12.0, 19.8);

            line(17.8, 4.2, 17.8, 8.6);
            p.drawEllipse(QPointF(17.8, 10.6), 2.0, 2.0);
            line(17.8, 12.6, 17.8, 19.8);
            break;
        }
    }
}

} // namespace detail

inline QPixmap renderIconPixmap(IconId id, const QColor& color, int logicalPx = 16,
                                double strokeWidth = 1.55, qreal dprOverride = 0.0) {
    const int px = std::max(8, logicalPx);
    const qreal dpr = defaultIconRenderDpr(dprOverride);
    const int dprX100 = static_cast<int>(std::lround(dpr * 100.0));
    const int strokeX100 = static_cast<int>(std::lround(std::clamp(strokeWidth, 0.0, 10.0) * 100.0));
    const QString key = buildIconCacheKey(static_cast<uint32_t>(std::to_underlying(id)),
                                          color.rgba(), px, strokeX100, dprX100);

    QPixmap pix;
    if (QPixmapCache::find(key, &pix)) {
        return pix;
    }

    const int physPx = std::max(1, static_cast<int>(std::lround(static_cast<qreal>(px) * dpr)));
    pix = QPixmap(physPx, physPx);
    pix.setDevicePixelRatio(dpr);
    pix.fill(Qt::transparent);

    QPainter painter(&pix);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const double scale = static_cast<double>(px) / 24.0;
    painter.scale(scale, scale);

    // Explicit optical stroke width in 24x24 design space by logical pixel tier:
    const double opticalStroke = (px <= 13) ? 1.95 : (px <= 16) ? 1.70 : 1.45;
    const double ratio = (strokeWidth > 0.0) ? (strokeWidth / 1.55) : 1.0;
    detail::drawVectorIcon24(painter, id, color, std::clamp(opticalStroke * ratio, 1.25, 2.35));
    painter.end();

    QPixmapCache::insert(key, pix);
    return pix;
}

inline QIcon renderIcon(IconId id, const QColor& color, int logicalPx = 16,
                        double strokeWidth = 1.55, qreal dprOverride = 0.0) {
    QIcon icon;
    icon.addPixmap(renderIconPixmap(id, color, logicalPx, strokeWidth, dprOverride), QIcon::Normal);
    QColor disabled = color;
    disabled.setAlphaF(color.alphaF() * 0.42);
    icon.addPixmap(renderIconPixmap(id, disabled, logicalPx, strokeWidth, dprOverride),
                   QIcon::Disabled);
    return icon;
}

// Aurry v5 Monolithic Precision Prism Emblem (Alabaster-Zinc x Obsidian Ink + Cobalt-Iris):
// Crisp geometric monochrome 'A' monogram punctuated by a single surgical Cobalt-Iris fulcrum.
// Light Mode: Machined Obsidian squircle (#13161B) + Ceramic White 'A' + Cobalt-Iris fulcrum.
// Dark Mode:  Inverted Ceramic Alabaster squircle (#F2F4F7) + Obsidian Ink 'A' + Cobalt-Iris fulcrum
//             (razor-sharp top-left brand sovereignty on #0D0E10 dark chrome, zero muddy grey box!).
inline QPixmap renderBrandMark(int logicalPx = 28, bool darkMode = false,
                               qreal dprOverride = 0.0) {
    const int px = std::max(16, logicalPx);
    const qreal dpr = defaultIconRenderDpr(dprOverride);
    const int dprX100 = static_cast<int>(std::lround(dpr * 100.0));
    const QString key = buildBrandCacheKey(px, darkMode, dprX100);

    QPixmap pix;
    if (QPixmapCache::find(key, &pix)) {
        return pix;
    }

    const int physPx = std::max(1, static_cast<int>(std::lround(static_cast<qreal>(px) * dpr)));
    pix = QPixmap(physPx, physPx);
    pix.setDevicePixelRatio(dpr);
    pix.fill(Qt::transparent);

    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing, true);
    const double s = static_cast<double>(px) / 32.0;
    p.scale(s, s);

    // 1. Machined squircle body (Light: Deep Obsidian; Dark: Inverted Ceramic Alabaster)
    const QRectF base(1.5, 1.5, 29.0, 29.0);
    QLinearGradient bgGrad(base.topLeft(), base.bottomLeft());
    if (darkMode) {
        bgGrad.setColorAt(0.0, QColor("#F8F9FB"));
        bgGrad.setColorAt(1.0, QColor("#E9ECF1"));
    } else {
        bgGrad.setColorAt(0.0, QColor("#1C2027"));
        bgGrad.setColorAt(1.0, QColor("#101318"));
    }
    p.setPen(QPen(darkMode ? QColor("#DCE0E8") : QColor("#0B0D12"), 0.85));
    p.setBrush(bgGrad);
    p.drawRoundedRect(base, 7.6, 7.6);

    // Subtle top machined chamfer catch
    p.setPen(QPen(QColor(255, 255, 255, darkMode ? 175 : 34), 0.75, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(8.4, 2.35), QPointF(23.6, 2.35));

    // 2. Unified architectural monochrome 'A' monogram (two crisp symmetric pillars)
    const QColor glyphInk = darkMode ? QColor("#111318") : QColor("#F8F9FB");
    const QColor cobaltFulcrum = QColor("#2E60DA");

    QPainterPath archA;
    // Outer silhouette of precision geometric 'A'
    archA.moveTo(14.55, 7.2);
    archA.lineTo(17.45, 7.2);
    archA.lineTo(24.1, 24.1);
    archA.lineTo(20.65, 24.1);
    archA.lineTo(16.0, 11.75);
    archA.lineTo(11.35, 24.1);
    archA.lineTo(7.9, 24.1);
    archA.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(glyphInk);
    p.drawPath(archA);

    // 3. Single surgical Cobalt-Iris geometric fulcrum node centered inside the aperture
    p.setBrush(cobaltFulcrum);
    p.drawEllipse(QPointF(16.0, 19.7), 2.35, 2.35);

    p.end();

    QPixmapCache::insert(key, pix);
    return pix;
}

} // namespace aurry::ui
