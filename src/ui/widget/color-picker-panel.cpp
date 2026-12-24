// SPDX-License-Identifier: GPL-2.0-or-later
//
// Created by Michael Kowalski on 5/27/24.
//
#include "color-picker-panel.h"

#include <glib/gi18n.h>
#include <gtkmm/adjustment.h>
#include <gtkmm/aspectframe.h>
#include <gtkmm/box.h>
#include <gtkmm/stack.h>
#include <gtkmm/togglebutton.h>
#include <string>
#include <utility>

#include "color-entry.h"
#include "color-plate.h"
#include "color-preview.h"
#include "color-page.h"
#include "color-wheel.h"
#include "desktop.h"
#include "generic/icon-combobox.h"
#include "generic/spin-button.h"
#include "document.h"
#include "inkscape.h"
#include "colors/color.h"
#include "colors/manager.h"
#include "colors/document-cms.h"
#include "colors/spaces/base.h"
#include "colors/spaces/cms.h"
#include "ui/tools/dropper-tool.h"
#include "ui/util.h"

const std::string spinner_pattern = "999.9%";
constexpr int ROW_PLATE = 0; // color plate, if any
constexpr int ROW_EDIT = 1;  // dropper, rgb edit box, color type selector
constexpr int ROW_PAGE = 3;  // color page with sliders

namespace Inkscape::UI::Widget {

using namespace Colors;

class ColorPickerPanelImpl : public ColorPickerPanel {
public:
    ColorPickerPanelImpl(PlateType type, std::shared_ptr<ColorSet> color, bool with_expander);

    void update_color() {
        if (_color_set && !_color_set->isEmpty()) {
            auto color = _color_set->getAverage();
            if (!_color_space) {
                set_color_space(color.getSpace());
            }
            _preview.setRgba32(color.toRGBA());
            if (_plate) { _plate->set_color(color); }
        }
    }

    void remove_widgets() {
        if (_page) {
            _page->detach_page(_first_column, _last_column);
            // detach existing page
            remove(*_page);
            _page = nullptr;
        }
        if (_plate) {
            // removed managed wheel
            remove(_plate->get_widget());
            _plate = nullptr;
        }
    }

    void create_color_page(std::shared_ptr<Colors::Space::AnySpace> const &space, PlateType plate_type) {
        _page = std::make_unique<ColorPage>(space, _color_set);
        _page->show_expander(false);
        _page->set_spinner_size_pattern(spinner_pattern);
        _page->attach_page(_first_column, _last_column);
        attach(*_page, 0, ROW_PAGE, 3);
        if (plate_type == Circle) {
            _plate = _page->create_color_wheel(space->getComponentType(), true);
            if (_plate) {
                _plate->get_widget().set_margin_top(4);
                _plate->get_widget().set_margin_bottom(4);
            }
        }
        else if (plate_type == Rect) {
            _plate = _page->create_color_wheel(space->getComponentType(), false);
            if (_plate) {
                _plate->get_widget().set_margin_bottom(0);
            }
        }
        if (_plate) {
            _plate->get_widget().set_expand();
            // counter internal padding reserved to show the current color indicator; align plate with the below widgets
            _plate->get_widget().set_margin_start(-4);
            _plate->get_widget().set_margin_end(-4);
            attach(_plate->get_widget(), 0, ROW_PLATE, 3);
        }
        update_color();
    }

    Widget* add_gap(int size, int row) {
        auto gap = Gtk::make_managed<Gtk::Box>();
        gap->set_size_request(1, size);
        attach(*gap, 0, row);
        return gap;
    }

    std::shared_ptr<Colors::Space::AnySpace> get_best_picker_space(std::shared_ptr<Colors::Space::AnySpace> const &space)
    {
        // For each space, we remember the color picker we last used. Mapping between the two.
        auto last_used = Preferences::get()->getString(Colors::Picker::prefPathLastPicker(space->getName()));
        std::shared_ptr<Colors::Space::AnySpace> picker;
        if (!last_used.empty()) {
            picker = Colors::Manager::get().find(last_used);
            if (!picker && _document) {
                picker = _document->getDocumentCMS().getSpaceByName(last_used);
            }
        }
        if (!picker) {
            picker = space->getBestPicker();
        }
        return picker;
    }
    void set_best_picker_space(std::shared_ptr<Colors::Space::AnySpace> const &space) {
        auto picker_space = get_best_picker_space(space);

        // This will call set_picker_space in the signal, do not block.
        if (!picker_space || !_picker_choice.set_active_by_id(picker_space->getId())) {
            // Fall back to the default best picker because the pref might have gone
            if (!_picker_choice.set_active_by_id(space->getBestPicker()->getId())) {
                // Attempt to get the non-saved best picker because the saved picker was unavailable
                // Set backup when the saved picker is unavailable (if any was even built yet)
                _picker_choice.set_active_by_pos(0);
            }
        }

    }
    void set_last_picker_space(std::shared_ptr<Colors::Space::AnySpace> const &space, std::shared_ptr<Colors::Space::AnySpace> const &picker)
    {
        Preferences::get()->setString(Colors::Picker::prefPathLastPicker(space->getName()), picker->getName());
    }

    void set_desktop(SPDesktop* dekstop) override;
    void set_document(SPDocument* document) override;
    void set_independent() override;
    void set_picker_space(std::shared_ptr<Colors::Space::AnySpace> const &space) override;
    void set_color_space(std::shared_ptr<Colors::Space::AnySpace> const &space) override
    {
        if (_color_space != space) {
            _color_space = space;
            _picker_choice.set_sensitive((bool)_color_space);
            set_best_picker_space(space);
        }
    }
    void set_plate_type(PlateType plate) override;
    PlateType get_plate_type() const override;
    void switch_page(std::shared_ptr<Colors::Space::AnySpace> const &space, PlateType plate_type);
    void pick_color();
    void rebuild_color_space_list();

    Glib::RefPtr<Gtk::SizeGroup> get_first_column_size() override {
        return _first_column;
    }

    Glib::RefPtr<Gtk::SizeGroup> get_last_column_size() override {
        return _last_column;
    }

    sigc::signal<void (std::shared_ptr<Colors::Space::AnySpace> const &space)> get_color_space_changed() override {
        return _color_space_changed;
    }

    Glib::RefPtr<Gtk::SizeGroup> _first_column = Gtk::SizeGroup::create(Gtk::SizeGroup::Mode::HORIZONTAL);
    Glib::RefPtr<Gtk::SizeGroup> _last_column = Gtk::SizeGroup::create(Gtk::SizeGroup::Mode::HORIZONTAL);
    // eye dropper - color picker
    Gtk::ToggleButton _dropper;
    // frame for RGB edit box
    Gtk::Box _frame;
    ColorPreview _preview;
    ColorEntry _color_edit;
    //todo: let user choose display/input format of ColorEntry
    // Gtk::MenuButton _display_choices;
    // color type space selector
    IconComboBox _picker_choice = IconComboBox(true, IconComboBox::LabelOnly);
    bool _with_expander = true;
    // color space this picker is working in
    std::shared_ptr<ColorSet> _color_set;
    std::shared_ptr<Colors::Space::AnySpace> _color_space;
    PlateType _plate_type;
    std::unique_ptr<ColorPage> _page;
    ColorWheel* _plate = nullptr;
    bool _color_picking_requested = false;
    sigc::scoped_connection _color_picking;
    SPDocument* _document = nullptr;
    SPDesktop* _desktop = nullptr;
    sigc::signal<void (std::shared_ptr<Colors::Space::AnySpace> const &)> _color_space_changed;
    sigc::scoped_connection _tool_changed;
    sigc::scoped_connection _cms_space_changed;
    sigc::scoped_connection _picker_choice_signal;
    std::unique_ptr<Preferences::PreferencesObserver> _prefs_observer;
};

std::unique_ptr<ColorPickerPanel> ColorPickerPanel::create(PlateType type, std::shared_ptr<ColorSet> color) {
    return std::make_unique<ColorPickerPanelImpl>(type, color, false);
}
ColorPickerPanel *ColorPickerPanel::make_managed(PlateType type, std::shared_ptr<ColorSet> color) {
    return Gtk::make_managed<ColorPickerPanelImpl>(type, color, false);
}

ColorPickerPanelImpl::ColorPickerPanelImpl(PlateType type, std::shared_ptr<ColorSet> color, bool with_expander):
    _color_edit(color),
    _with_expander(with_expander),
    _color_set(color),
    _plate_type(type)
{
    _color_set->signal_changed.connect([this]() { update_color(); });

    set_row_spacing(0);
    set_column_spacing(0);

    _picker_choice.set_label_max_chars(10);
    _picker_choice.refilter();
    _picker_choice.set_tooltip_text(_("Select color picker type"));
    // Important: add "regular" class to render non-symbolic color icons;
    // otherwise they will be rendered black&white
    _picker_choice.add_css_class("regular");
    _picker_choice.set_sensitive(false);
    _picker_choice_signal = _picker_choice.signal_changed().connect([this](int id) {
        _picker_choice_signal.block();
        if (id == -1 || !_color_space) {
            // Setup, ignore change signal
        } else {
            if (auto picker_space = (_document ? _document->getDocumentCMS().getSpaceById(id)
                                               : Colors::Manager::get().findById(id))) {
                set_last_picker_space(_color_space, picker_space);
                set_picker_space(picker_space);
                _color_space_changed.emit(picker_space);
            } else {
                g_error("Couldn't find picker color space %d", id);
            }
        }
        _picker_choice_signal.unblock();
    });

    // color picker button
    _dropper.set_icon_name("color-picker");
    _dropper.set_visible(false);
    _first_column->add_widget(_dropper);
    _dropper.signal_clicked().connect([this]() { pick_color(); });
    // RGB edit box
    _frame.set_hexpand();
    _frame.set_spacing(4);
    _frame.add_css_class("border-box");
    _frame.add_css_class("entry-box");
    // match frame size visually with color sliders width
    _frame.set_margin_start(8);
    _frame.set_margin_end(8);
    _preview.setStyle(ColorPreview::Simple);
    _preview.set_frame(true);
    _preview.set_border_radius(0);
    _preview.set_size_request(16, 16);
    _preview.set_checkerboard_tile_size(4);
    _preview.set_margin_start(4);
    _preview.set_halign(Gtk::Align::START);
    _preview.set_valign(Gtk::Align::CENTER);
    _frame.append(_preview);
    _color_edit.set_hexpand();
    _color_edit.set_has_frame(false);
    _color_edit.set_alignment(Gtk::Align::CENTER);
    _color_edit.add_css_class("small-entry");
    _color_edit.set_margin_end(4);
    _frame.append(_color_edit);

    // color space type selector
    _picker_choice.set_halign(Gtk::Align::END);
    _last_column->add_widget(_picker_choice);

    Widget* one_row[3] ={&_dropper, &_frame, &_picker_choice};
    for (auto widget : one_row) {
        widget->set_margin_top(4);
        widget->set_margin_bottom(4);
    }
    attach(_dropper, 0, ROW_EDIT);
    attach(_frame, 1, ROW_EDIT);
    attach(_picker_choice, 2, ROW_EDIT);

    if (!_color_set->isEmpty()) {
        update_color();
    } else {
        set_color_space(color->getBestSpace());
    }
}

void ColorPickerPanelImpl::set_desktop(SPDesktop* dekstop) {
    _tool_changed.disconnect();
    _desktop = dekstop;
    if (_desktop) {
        _tool_changed = _desktop->connectEventContextChanged([this](SPDesktop *desktop, UI::Tools::ToolBase *tool) {
            auto dropper = dynamic_cast<Tools::DropperTool*>(tool);
            if (dropper && _color_picking_requested) {
                _color_picking = dropper->onetimepick_signal.connect([this](auto& color) {
                    _color_set->setAll(color);
                });
            }
            if (_color_picking && !dropper) {
                _color_picking.disconnect();
            }
            _dropper.set_active(bool(dropper));
            _dropper.set_sensitive(_color_picking || !dropper);
            _color_picking_requested = false;
        });
    }
    // Disable color picker with no desktop
    _dropper.set_visible(_desktop);
}

void ColorPickerPanelImpl::set_document(SPDocument* doc) {
    _document = doc;
    _cms_space_changed.disconnect();
    _color_edit.setDocument(doc);
    if (_document) {
        _cms_space_changed = _document->getDocumentCMS().connectChanged([this]() {
            rebuild_color_space_list();
        });
    }
    rebuild_color_space_list();
}

void ColorPickerPanelImpl::set_independent()
{
    set_desktop(nullptr);
    set_document(nullptr);
}

void ColorPickerPanelImpl::set_picker_space(std::shared_ptr<Colors::Space::AnySpace> const &space) {
    switch_page(space, _plate_type);
}

void ColorPickerPanelImpl::set_plate_type(PlateType plate) {
    if (plate == _plate_type) return;

    switch_page(_color_space, plate);
}

void ColorPickerPanelImpl::rebuild_color_space_list()
{
    int previous = _picker_choice.get_active_row_id();
    bool set_previous = false;

    if (previous > -1) {
        // We block when there was a previous selection, otherwise
        // our initial value is compromised and it gets confused
        // if the best new picker is the first one.
        _picker_choice_signal.block();
    }

    // We need to list color SPACES, not color PICKERS. A picker is the FORM that a color
    // space can use to select its components, and includes settings specifiic to all pickers
    // of that type. AND for all the internal SPACES there is one PICKER and visa versa.
    //
    // But for CMS you have ONE picker and MANY spaces instead.
    _picker_choice.clear();

    auto prefs = Preferences::get();

    for (auto&& picker : Manager::get().pickers()) {
        if (prefs->getBool(picker->getPrefPath("visible"), true)) {
            if (auto space = Manager::get().find(picker->getType())) {
                _picker_choice.add_row(picker->getIconName(), _(picker->getName().c_str()), space->getId());
                set_previous = set_previous || space->getId() == previous;
            } else if (picker->getType() == Colors::Space::Type::CMS && _document) {
                auto cms_spaces = _document->getDocumentCMS().getSpaces();
                if (!cms_spaces.empty()) {
                    _picker_choice.add_separator();
                    for (auto&& cms : cms_spaces) {
                        _picker_choice.add_row(cms->getIcon(), _(cms->getShortName().c_str()), cms->getId());
                        set_previous = set_previous || cms->getId() == previous;
                    }
                }
            }
        }
    }
    _prefs_observer = prefs->createObserver(Colors::Picker::prefPath(), [=, this](const Preferences::Entry& entry) {
        if (entry.getEntryName() == "visible") {
            // Rebuild on visible toggles, but not for anything else
            rebuild_color_space_list();
        }
    });

    if (set_previous) {
        // Put the color space back the way it was by selecting the right id.
        _picker_choice.set_active_by_id(previous);
    }

    if (previous > -1) {
        _picker_choice_signal.unblock();
    } else if (!set_previous && _color_space) {
        // This means the color space was set before the very first rebuild
        // or the last selected picker space disapeared for some reason.
        set_best_picker_space(_color_space);
    }
}

void ColorPickerPanelImpl::switch_page(std::shared_ptr<Colors::Space::AnySpace> const &space, PlateType plate_type) {
    remove_widgets();
    create_color_page(space, plate_type);
    _plate_type = plate_type;
}

ColorPickerPanel::PlateType ColorPickerPanelImpl::get_plate_type() const {
    return _plate_type;
}

ColorPickerPanel::PlateType get_plate_type_preference(const char* pref_path_base, ColorPickerPanel::PlateType def_type) {
    Glib::ustring path(pref_path_base);
    return static_cast<ColorPickerPanel::PlateType>(Preferences::get()->getIntLimited(path + "/color-plate", def_type, 0, 2));
}

void set_plate_type_preference(const char* pref_path_base, ColorPickerPanel::PlateType type) {
    Glib::ustring path(pref_path_base);
    Preferences::get()->setInt(path + "/color-plate", type);
}

void ColorPickerPanelImpl::pick_color() {
    if (!_color_picking) {
        // Tool changes may be threaded so we watch for tool changes and
        // set out request for color picking so it can be seen by that watcher.
        _color_picking_requested = true;
        // Close parent popover to release input grab
        UI::close_parent_popover(*this);
    }
    Tools::sp_toggle_dropper(_desktop);
}

} // namespace
