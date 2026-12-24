// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file
 * Page toolbar
 */
/* Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *   Vaibhav Malik <vaibhavmalik2018@gmail.com>
 *
 * Copyright (C) 2021 Martin Owens
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#ifndef INKSCAPE_UI_TOOLBAR_PAGE_TOOLBAR_H
#define INKSCAPE_UI_TOOLBAR_PAGE_TOOLBAR_H

#include <gtkmm/menubutton.h>
#include <gtkmm/snapshot.h>
#include <gtkmm/togglebutton.h>
#include "svg/svg-box.h"
#include "toolbar.h"
#include "ui/widget/generic/snapshot-widget.h"
#include "ui/operation-blocker.h"
#include "ui/widget/spinbutton.h"

namespace Gtk {
class ComboBoxText;
class Entry;
class EntryCompletion;
class Label;
class ListStore;
class Popover;
class Button;
class Builder;
class Separator;
} // namespace Gtk

class SPDocument;
class SPPage;

namespace Inkscape {

class PaperSize;

namespace UI {
namespace Widget {
class MathSpinButton;
}

namespace Tools {
class ToolBase;
} // namespace Tools

namespace Toolbar {

class PageToolbar : public Toolbar
{
public:
    PageToolbar();
    ~PageToolbar() override;

    void setDesktop(SPDesktop *desktop) override;

private:
    PageToolbar(Glib::RefPtr<Gtk::Builder> const &builder);

    void labelEdited();
    void bleedsEdited();
    void marginsEdited();
    void marginSideEdited(BoxSide side, UI::Widget::SpinButton const &entry);
    void sizeChoose(const std::string &preset_key);
    void sizeChanged();
    void setLabelText(SPPage *page = nullptr);
    void setSizeText(SPPage *page = nullptr, bool display_only = true);
    void setMarginText(SPPage *page = nullptr);

    SPDocument *_document = nullptr;

    void toolChanged(SPDesktop *desktop, Inkscape::UI::Tools::ToolBase *tool);
    void pagesChanged(SPPage *new_page);
    void selectionChanged(SPPage *page);
    void selectionModified(SPPage *page);
    void populate_sizes();
    void updateLinkStates();
    void updateMarginsUI();

    sigc::scoped_connection _doc_connection;
    sigc::scoped_connection _pages_changed;
    sigc::scoped_connection _page_selected;
    sigc::scoped_connection _page_modified;

    Gtk::ComboBoxText &_combo_page_sizes;
    Gtk::Entry *_entry_page_sizes;
    Gtk::Box &_text_page_margins_box;
    Gtk::Entry &_text_page_margins;
    Gtk::MenuButton &_text_page_margins_btn;
    Gtk::ToggleButton &_link_h_v;
    Gtk::ToggleButton &_link_h;
    Gtk::ToggleButton &_link_v;
    Gtk::Label &_label_top;
    Gtk::Label &_label_bottom;
    Gtk::Label &_label_left;
    Gtk::Label &_label_right;
    Gtk::Label &_label_top_bottom;
    Gtk::Label &_label_left_right;
    Gtk::Label &_label_margin;
    Inkscape::UI::Widget::SnapshotWidget &_link_h_v_deco;
    Gtk::Popover &_margin_popover;
    Gtk::Popover &_margin_info_popover;
    Gtk::Entry &_text_page_bleeds;
    Gtk::Entry &_text_page_label;
    Gtk::Label &_label_page_pos;
    Gtk::Button &_btn_page_duplicate;
    Gtk::Button &_btn_page_backward;
    Gtk::Button &_btn_page_foreward;
    Gtk::Button &_btn_page_delete;
    Gtk::Button &_btn_move_toggle;
    Gtk::Separator &_sep1;

    Glib::RefPtr<Gtk::ListStore> _sizes_list;
    Glib::RefPtr<Gtk::ListStore> _sizes_search;

    UI::Widget::SpinButton &_margin_top;
    UI::Widget::SpinButton &_margin_right;
    UI::Widget::SpinButton &_margin_bottom;
    UI::Widget::SpinButton &_margin_left;

    bool _link_h_v_active = true;
    bool _link_v_active = true;
    bool _link_h_active = true;

    std::unique_ptr<UI::Widget::UnitTracker> _unit_tracker;
    OperationBlocker _blocker;
    std::array<std::remove_cv_t<std::pair<Inkscape::UI::Widget::SpinButton &, BoxSide>>, 4UL> const _pairs = std::to_array({std::pair<UI::Widget::SpinButton &, BoxSide>
         {_margin_top, BoxSide::BOX_TOP},
         {_margin_right, BoxSide::BOX_RIGHT},
         {_margin_bottom, BoxSide::BOX_BOTTOM},
         {_margin_left, BoxSide::BOX_LEFT}
    });

    double _unit_to_size(std::string number, std::string unit_str, std::string const &backup);

    Glib::ustring _linked_icon_name = "entries-linked-symbolic";
    Glib::ustring _unlinked_icon_name = "entries-unlinked-symbolic";
};

} // namespace Toolbar
} // namespace UI
} // namespace Inkscape

#endif // INKSCAPE_UI_TOOLBAR_PAGE_TOOLBAR_H

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :
