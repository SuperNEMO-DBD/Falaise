/* browser_tracks.cc
 *
 * Copyright (C) 2011 Xavier Garrido <garrido@lal.in2p3.fr>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 *
 */

// Ourselves:
#include <EventBrowser/view/browser_tracks.h>
// This project
#include <EventBrowser/view/browser_icons.h>
#include <EventBrowser/view/event_browser.h>
#include <EventBrowser/view/options_manager.h>
#include <EventBrowser/view/style_manager.h>

#include <EventBrowser/io/data_model.h>
#include <EventBrowser/io/event_server.h>

#include <EventBrowser/utils/root_utilities.h>

// Standard libraries:
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

// Third party
// - ROOT:
#include <TColor.h>
#include <TGCanvas.h>
#include <TGFrame.h>
#include <TGListTree.h>
#include <TGPicture.h>
#include <TGResourcePool.h>
#include <TMath.h>
#include <TSystem.h>

// - GSL:
#include <gsl/gsl_sf.h>

// - Bayeux/mctools:
#include <mctools/utils.h>
// - Bayeux/geomtools:
#include <geomtools/base_hit.h>
// - Falaise:
#include <falaise/snemo/datamodels/geomid_utils.h>
#include <falaise/snemo/datamodels/helix_trajectory_pattern.h>
#include <falaise/snemo/datamodels/line_trajectory_pattern.h>
#include <falaise/snemo/datamodels/polyline_trajectory_pattern.h>

// Need trailing ; to satisfy clang-format, but leads to -pedantic error, ignore
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
ClassImp(snemo::visualization::view::browser_tracks);
#pragma GCC diagnostic pop

namespace snemo {
namespace visualization {

namespace view {

class TGListTreeItemStdPlus : public TGListTreeItemStd {
 public:
  TGListTreeItemStdPlus(const char *name_ = nullptr, browser_tracks *bt_ = nullptr,
                        const TGPicture *open_pic_ = nullptr, const TGPicture *close_pic_ = nullptr,
                        bool checked_ = false);
  ~TGListTreeItemStdPlus() override;

  void CheckChildren(TGListTreeItem *item, Bool_t state) override;

 private:
  browser_tracks *fBrowser;
};

TGListTreeItemStdPlus::TGListTreeItemStdPlus(const char *name_, browser_tracks *bt_,
                                             const TGPicture *open_pic_,
                                             const TGPicture *close_pic_, const bool checked_)
    : TGListTreeItemStd(gClient, name_, open_pic_, close_pic_, checked_), fBrowser(bt_) {}

TGListTreeItemStdPlus::~TGListTreeItemStdPlus() = default;

void TGListTreeItemStdPlus::CheckChildren(TGListTreeItem *item, Bool_t state) {
  // Code a bit hacked from default TGListTreeItemStd in order
  // to only check 'default' trajectory and not everything
  if (item == nullptr) {
    return;
  }

  while (item != nullptr) {
    if (state) {
      if (!item->IsChecked()) {
        const int id = (intptr_t)item->GetUserData();
        // Check item only if 'default' key is active
        if (id < 0 && (fBrowser != nullptr)) {
          // Search in which dictionnary the item comes from:
          datatools::properties *properties = fBrowser->get_item_properties(id);

          if (properties->has_flag("default")) {
            item->CheckItem(true);
          } else {
            properties->update(browser_tracks::CHECKED_FLAG, false);
          }
        } else {
          item->CheckItem();
        }
      }
    } else {
      if (item->IsChecked()) {
        item->Toggle();
      }
    }
    if (item->GetFirstChild() != nullptr) {
      CheckChildren(item->GetFirstChild(), state);
    }
    item->UpdateState();
    item = item->GetNextSibling();
  }
}

//______________________________________________________________________________

const std::string browser_tracks::CHECKED_FLAG = "snvisu.check_flag";
const std::string browser_tracks::COLOR_FLAG = "snvisu.color_flag";
const std::string browser_tracks::HIGHLIGHT_FLAG = "snvisu.highlight_flag";

bool browser_tracks::is_initialized() const { return _initialized_; }

// ctor:
browser_tracks::browser_tracks(TGCompositeFrame *main_, io::event_server *server_) {
  _initialized_ = false;
  _server_ = server_;
  _browser_ = nullptr;
  _main_ = nullptr;
  this->_at_init_(main_);
}

// dtor:
browser_tracks::~browser_tracks() {
  this->reset();

  for (auto &_icon : _icons_) {
    delete _icons_[_icon.first];
  }

  delete _tracks_list_box_;

  _main_->Cleanup();
}

void browser_tracks::initialize(TGCompositeFrame *main_) {
  this->_at_init_(main_);
  _initialized_ = true;
}

void browser_tracks::_at_init_(TGCompositeFrame *main_) {
  // Keep track of main frame in order to regenerate it for
  // different detector setup
  _main_ = main_;
  _main_->SetCleanup(kDeepCleanup);

  // event browser frame : this sucks but this is needed to
  // connect button with action. In order to instantiate
  // properly the number of parent, one has to count how many
  // frames have been instantiated until here
  auto *parent = (TGCompositeFrame *)_main_->GetParent()
                     ->GetParent()
                     ->GetParent()
                     ->GetParent()
                     ->GetParent()
                     ->GetParent();

  _browser_ = dynamic_cast<event_browser *>(parent);
  DT_THROW_IF(!_browser_, std::logic_error, "Event_browser can't be cast from frame!");

  this->_at_construct_();
}

void browser_tracks::_at_construct_() {
  const int width = _main_->GetWidth();
  const int height = _main_->GetHeight();

  auto *canvas = new TGCanvas(_main_, width, height);
  _tracks_list_box_ = new TGListTree(canvas, kHorizontalFrame);

  _main_->AddFrame(canvas, new TGLayoutHints(kLHintsExpandX | kLHintsExpandY | kLHintsBottom));

  _tracks_list_box_->Connect("Checked(TObject *,Bool_t)",
                             "snemo::visualization::view::browser_tracks", this,
                             "item_checked(TObject *,bool)");

  _tracks_list_box_->Connect("DoubleClicked(TGListTreeItem *,Int_t)",
                             "snemo::visualization::view::browser_tracks", this,
                             "item_selected(TGListTreeItem *,int)");
}

void browser_tracks::clear() {
  for (auto &item : _item_list_) {
    _tracks_list_box_->DeleteItem(item);
  }

  _item_list_.clear();

  _item_id_ = 0;
  _properties_dictionnary_.clear();
  _base_hit_dictionnary_.clear();
}

void browser_tracks::reset() { this->clear(); }

void browser_tracks::update() {
  this->clear();

  if (!_server_->is_initialized()) {
    DT_LOG_WARNING(options_manager::get_instance().get_logging_priority(),
                   "Event server has not been initialized !");
    return;
  }

  this->_update_event_header();
  this->_update_simulated_data();
  this->_update_digitized_data();
  this->_update_precalibrated_data();
  this->_update_calibrated_data();
  this->_update_tracker_clustering_data();
  this->_update_tracker_trajectory_data();
  this->_update_particle_track_data();

  _tracks_list_box_->MapSubwindows();
  _main_->GetClient()->NeedRedraw(_tracks_list_box_);
}

void browser_tracks::_update_event_header() {
  // Grab event and other resources. Here nothing is constant
  // since properties will be modified here and used later
  // through 'checking' and 'double_clicking' actions:
  const io::event_record &event = _server_->grab_event();

  std::ostringstream label;
  std::ostringstream tip_text;

  // 'event_header' availability:
  if (!event.has(io::EH_LABEL)) {
    label << "Event #" << _server_->get_current_event_number();
  } else {
    const auto &eh = event.get<snemo::datamodel::event_header>(io::EH_LABEL);

    label << "Run #" << eh.get_id().get_run_number() << " - "
          << "Event #" << eh.get_id().get_event_number();
    if (options_manager::get_instance().get_option_flag(DUMP_INTO_TOOLTIP)) {
      // Here we use the event_server dump method since it
      // gives much more info on the event record
      boost::property_tree::ptree tree_opt;
      tree_opt.put("list_properties", true);
      eh.print_tree(tip_text, tree_opt);
      //_server_->dump_event(tip_text);
    }
  }

  // Add 'event_header' information as top item:
  _top_item_ = _tracks_list_box_->AddItem(
      nullptr, label.str().c_str(), _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
  _item_list_.push_back(_top_item_);
  _top_item_->SetCheckBox(false);
  _top_item_->SetUserData((void *)(intptr_t)++_item_id_);
  if (!tip_text.str().empty()) {
    _top_item_->SetTipText(tip_text.str().c_str());
  } else {
    _top_item_->SetTipText("Double click to expand event record");
  }
  _tracks_list_box_->OpenItem(_top_item_);
}

void browser_tracks::_update_simulated_data() {
  const options_manager &options_mgr = options_manager::get_instance();

  // Grab event and other resources. Here nothing is constant
  // since properties will be modified here and used later
  // through 'checking' and 'double_clicking' actions:
  io::event_record &event = _server_->grab_event();

  // 'simulated_data' availability:
  if (!event.has(io::SD_LABEL)) {
    return;
  }

  auto &sd = event.grab<mctools::simulated_data>(io::SD_LABEL);

  if (!options_mgr.get_option_flag(SHOW_MC_VERTEX) && !options_mgr.get_option_flag(SHOW_MC_HITS)) {
    return;
  }

  // Add 'simulated_data' folder as sub item:
  const std::string data_bank_name = "Simulated data (" + io::SD_LABEL + ")";
  TGListTreeItem *item_simulated_data =
      _tracks_list_box_->AddItem(_top_item_, data_bank_name.c_str(), _get_colored_icon_("ofolder"),
                                 _get_colored_icon_("folder"));
  _tracks_list_box_->OpenItem(item_simulated_data);
  item_simulated_data->SetCheckBox(false);
  item_simulated_data->SetUserData((void *)(intptr_t)++_item_id_);

  if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
    std::ostringstream tip_text;
    boost::property_tree::ptree sd_print_options;
    sd_print_options.put("list_primary_particles", false);
    sd.print_tree(tip_text, sd_print_options);
    item_simulated_data->SetTipText(tip_text.str().c_str());
  } else {
    item_simulated_data->SetTipText("Double click to expand simulated data");
  }

  // Item id for 'properties' dictionnary:
  int &icheck_id = _item_id_;

  // Add a folder relative to primary event info.
  if (options_mgr.get_option_flag(SHOW_MC_VERTEX)) {
    mctools::simulated_data::primary_event_type &pevent = sd.grab_primary_event();
    const std::string &a_label = pevent.get_label();
    TGListTreeItem *item_primary_event = _tracks_list_box_->AddItem(
        item_simulated_data,
        std::string("Primary particles" + (!a_label.empty() ? " - " + a_label : "")).c_str(),
        _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
    _tracks_list_box_->OpenItem(item_primary_event);
    item_primary_event->SetCheckBox(false);
    item_primary_event->SetUserData((void *)(intptr_t)++icheck_id);

    genbb::primary_event::particles_col_type &particles = pevent.grab_particles();

    for (auto &particle : particles) {
      std::ostringstream label;
      label.precision(3);
      label.setf(std::ios::fixed, std::ios::floatfield);
      label << particle.get_particle_label() << " particle: E = ";
      utils::root_utilities::get_prettified_energy(label, particle.get_kinetic_energy());
      label << ", t = ";
      utils::root_utilities::get_prettified_time(label, particle.get_time());
      label << " - (px, py, pz) = " << particle.get_momentum() / CLHEP::MeV << " MeV, "
            << "(x, y, z) = ";
      if (sd.has_vertex()) {
        label << sd.get_vertex() / CLHEP::mm << " mm";
      } else {
        label << "no vertex position";
      }

      const std::string hex_str = utils::root_utilities::get_hex_color(kViolet);
      TGListTreeItem *item_particle = _tracks_list_box_->AddItem(
          item_primary_event, label.str().c_str(), _get_colored_icon_("vertex", hex_str, true),
          _get_colored_icon_("vertex", hex_str));
      item_particle->SetCheckBox(particle.has_generation_id());
      item_particle->SetUserData((void *)(intptr_t) - (++icheck_id));
      // _properties_dictionnary_[-icheck_id] = &(pevent.grab_auxiliaries());
      _properties_dictionnary_[-icheck_id] = &(particle.grab_auxiliaries());
      std::ostringstream tip_text;
      if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
        particle.print_tree(tip_text);
      } else {
        tip_text << "Double click to highlight track "
                 << "and to dump info on terminal";
      }
      item_particle->SetTipText(tip_text.str().c_str());
    }
  }

  // Add MC step hits information:
  if (options_mgr.get_option_flag(SHOW_MC_TRACKS)) {
    // Get hit categories related to visual track
    std::vector<std::string> visual_categories;
    sd.get_step_hits_categories(visual_categories,
                                mctools::simulated_data::HIT_CATEGORY_TYPE_PREFIX, "__visu.tracks");
    using entry_type = std::pair<size_t, TGListTreeItem *>;
    std::map<int, entry_type> item_tracks;
    if (!visual_categories.empty()) {
      TGListTreeItem *item_mc_tracks =
          _tracks_list_box_->AddItem(item_simulated_data, "Simulated tracks",
                                     _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
      item_mc_tracks->SetCheckBox(false);
      item_mc_tracks->SetUserData((void *)(intptr_t)++icheck_id);

      TGListTreeItem *item_mc_highlight_step_hits =
          _tracks_list_box_->AddItem(item_simulated_data, "Highlighted simulated step hits",
                                     _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
      item_mc_highlight_step_hits->SetCheckBox(false);
      item_mc_highlight_step_hits->SetUserData((void *)(intptr_t)++icheck_id);
      for (const auto &category : visual_categories) {
        if (sd.has_step_hits(category)) {
          mctools::simulated_data::hit_handle_collection_type &hit_collection =
              sd.grab_step_hits(category);
          for (auto &it_hit : hit_collection) {
						if (not it_hit.has_data()) {
							continue;
						}
						mctools::base_step_hit &a_step = it_hit.grab();
            datatools::properties &a_auxiliaries = a_step.grab_auxiliaries();

            std::string name = a_step.get_particle_name();
            if (name == "e-") {
              name = "electron";
            }
            if (name == "e+") {
              name = "positron";
            }
            const size_t color = style_manager::get_instance().get_particle_color(name);
            const std::string hex_str = utils::root_utilities::get_hex_color(color);
            TGListTreeItem *item = nullptr;
            if (a_auxiliaries.has_flag(mctools::hit_utils::HIT_VISU_HIGHLIGHTED_KEY)) {
              item = item_mc_highlight_step_hits;
            } else {
              const int a_track_id = a_step.get_track_id();
              if (item_tracks.count(a_track_id) == 0u) {
                std::ostringstream track_label;
                track_label.precision(3);
                track_label.setf(std::ios::fixed, std::ios::floatfield);
                track_label << a_step.get_particle_name() << " track";
                if (a_step.is_primary_particle()) {
                  track_label << " (primary)";
                }
                item = _tracks_list_box_->AddItem(item_mc_tracks, track_label.str().c_str(),
                                                  _get_colored_icon_("track", hex_str),
                                                  _get_colored_icon_("track", hex_str));
                entry_type a_pair = std::make_pair(1, item);
                item_tracks.insert(std::make_pair(a_track_id, a_pair));
                item->SetUserData((void *)(intptr_t) - (++icheck_id));
                _base_hit_dictionnary_[-icheck_id] = &(a_step);
                _properties_dictionnary_[-icheck_id] = &(a_auxiliaries);
              } else {
                entry_type &a_entry = item_tracks[a_track_id];
                item = a_entry.second;
                a_entry.first++;
              }
              item->SetCheckBox(true);
            }

            // Add subsubitem:
            std::ostringstream label_hit;
            label_hit.precision(3);
            label_hit.setf(std::ios::fixed, std::ios::floatfield);
            label_hit << "Step #" << a_step.get_hit_id() << " - "
                      << "particle " << a_step.get_particle_name();
						if (a_step.has_kinetic_energy_start()) {
              label_hit << " / E1=";
              utils::root_utilities::get_prettified_energy(label_hit, a_step.get_kinetic_energy_start());
						}
						if (a_step.has_kinetic_energy_stop()) {
              label_hit << " / E2=";
              utils::root_utilities::get_prettified_energy(label_hit, a_step.get_kinetic_energy_stop());
						}
						if (a_step.has_step_length()) {
              label_hit << " / L=" << a_step.get_step_length() / CLHEP::mm << " mm";
						}
            if (a_step.get_energy_deposit() > 0.0) {
              label_hit << " / Edeposit = ";
              utils::root_utilities::get_prettified_energy(label_hit, a_step.get_energy_deposit());
            }
            TGListTreeItem *item_hit = _tracks_list_box_->AddItem(item, label_hit.str().c_str());
            item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
            _base_hit_dictionnary_[-icheck_id] = &(a_step);
            item_hit->SetPictures(_get_colored_icon_("step", hex_str, true),
                                  _get_colored_icon_("step", hex_str));

            std::ostringstream tip_text;
            if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
              a_step.tree_dump(tip_text);
            } else {
              tip_text << "Double click to highlight step hit "
                       << "and to dump info on terminal";
            }
            item_hit->SetTipText(tip_text.str().c_str());
          }
        }
      }
      // Update item text following the number of hits found
      for (auto &item_track : item_tracks) {
        entry_type a_entry = item_track.second;
        const size_t count = a_entry.first;
        TGListTreeItem *item = a_entry.second;
        std::ostringstream oss;
        oss << item->GetText();
        if (count == 0) {
          oss << " - no hits";
        } else {
          oss << " - " << count << " hit";
          if (count > 1) {
            oss << "s";
          }
        }
        item->SetText(oss.str().c_str());
      }
      // Update number of tracks
      std::ostringstream oss;
      oss << item_mc_tracks->GetText();
      const size_t count = item_tracks.size();
      if (count == 0) {
        oss << " - no tracks";
      } else {
        oss << " - " << count << " track";
        if (count > 1) {
          oss << "s";
        }
      }
      item_mc_tracks->SetText(oss.str().c_str());
    }
  }

  // Add MC hits information:
  if (options_mgr.get_option_flag(SHOW_MC_HITS)) {
    if (options_mgr.get_option_flag(SHOW_MC_CALORIMETER_HITS)) {
      TGListTreeItem *item_mc_calorimeter =
          _tracks_list_box_->AddItem(item_simulated_data, "Simulated calorimeter hits",
                                     _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
      item_mc_calorimeter->SetCheckBox(false);
      item_mc_calorimeter->SetUserData((void *)(intptr_t)++icheck_id);

      // Retrieve all category names except private category such as '__visual.tracks'
      std::vector<std::string> calo_categories;
      sd.get_step_hits_categories(calo_categories,
                                  mctools::simulated_data::HIT_CATEGORY_TYPE_PUBLIC);

      size_t ihit = 0;
      for (std::vector<std::string>::const_iterator iname = calo_categories.begin();
           iname != calo_categories.end(); ++iname) {
        const std::string &a_calo_name = *iname;

        // 2015/07/07 XG: Remove Geiger energy deposit since it is treated
        // in a particular way
        if (a_calo_name == "gg") {
          continue;
        }

        if (!sd.has_step_hits(a_calo_name)) {
          continue;
        }

        mctools::simulated_data::hit_handle_collection_type &hit_collection =
            sd.grab_step_hits(a_calo_name);
        ihit += hit_collection.size();

        for (auto &it_hit : hit_collection) {
					if (not it_hit.has_data()) {
						continue;
					}
					mctools::base_step_hit &a_step = it_hit.grab();
					
          std::string hex_str;
          if (a_step.get_auxiliaries().has_key(COLOR_FLAG)) {
            a_step.get_auxiliaries().fetch(COLOR_FLAG, hex_str);
            // TColor::GetColor (hex_str.c_str());
          }
          // Add subsubitem:
          std::ostringstream label_hit;
          label_hit.precision(3);
          label_hit.setf(std::ios::fixed, std::ios::floatfield);
          label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_step.get_hit_id() << ": "
						        // << a_step.get_geom_id() << " -";
										<< "[" << snemo::datamodel::om_label(a_step.get_geom_id()) << "]"
										<< " (" << snemo::datamodel::om_num(a_step.get_geom_id())  << ")"
                    << " - Energy deposit = ";
					utils::root_utilities::get_prettified_energy(label_hit, a_step.get_energy_deposit());
					label_hit << " - Time = ";
					utils::root_utilities::get_prettified_time(label_hit, a_step.get_time_start());

          TGListTreeItem *item_hit =
              _tracks_list_box_->AddItem(item_mc_calorimeter, label_hit.str().c_str());
          item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
          _base_hit_dictionnary_[-icheck_id] = &(a_step);
          item_hit->SetPictures(_get_colored_icon_("calorimeter", "", true),
                                _get_colored_icon_("calorimeter"));

          std::ostringstream tip_text;
          if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
            a_step.tree_dump(tip_text);
          } else {
            tip_text << "Double click to highlight calorimeter hit "
                     << "and to dump info on terminal";
          }
          item_hit->SetTipText(tip_text.str().c_str());
        }
      }
      // Update item text following the number of hits found
      std::ostringstream oss;
      oss << item_mc_calorimeter->GetText();
      ihit == 0 ? oss << " - no hits" : oss << " - " << ihit << " hits";
      item_mc_calorimeter->SetText(oss.str().c_str());
    }  // end of SHOW_MC_CALORIMETER_HITS

    if (options_mgr.get_option_flag(SHOW_MC_TRACKER_HITS)) {
      if (sd.has_step_hits("gg")) {
        TGListTreeItem *item_mc_tracker =
            _tracks_list_box_->AddItem(item_simulated_data, "Simulated tracker hits",
                                       _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
        item_mc_tracker->SetCheckBox(false);
        item_mc_tracker->SetUserData((void *)(intptr_t)++icheck_id);

        mctools::simulated_data::hit_handle_collection_type &hit_collection =
            sd.grab_step_hits("gg");

        for (auto &it_hit : hit_collection) {
					if (not it_hit.has_data()) {
						continue;
					}
          mctools::base_step_hit &a_step = it_hit.grab();

          // If color is available, add a color box close to the item:
          std::string hex_str;
          if (a_step.get_auxiliaries().has_key(COLOR_FLAG)) {
            a_step.get_auxiliaries().fetch(COLOR_FLAG, hex_str);
            // TColor::GetColor(hex_str.c_str());
          }
          // Add subsubitem:
          std::ostringstream label_hit;
          label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_step.get_hit_id() << ": "
						        // << a_step.get_geom_id();
										<< "[" << snemo::datamodel::gg_label(a_step.get_geom_id()) << "]"
										<< " (" << snemo::datamodel::gg_num(a_step.get_geom_id())  << ")"
										<< " - Radius = ";
					const geomtools::vector_2d radius_vector(a_step.get_position_start().x() - a_step.get_position_stop().x(),
																									 a_step.get_position_start().y() - a_step.get_position_stop().y());
					label_hit << std::setprecision(1) << std::fixed << radius_vector.mag()/CLHEP::mm << " mm"
										<< " - Height = " << a_step.get_position_start().z()/CLHEP::cm << " cm";

          TGListTreeItem *item_hit =
              _tracks_list_box_->AddItem(item_mc_tracker, label_hit.str().c_str());
          item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
          _base_hit_dictionnary_[-icheck_id] = &(a_step);
          item_hit->SetPictures(_get_colored_icon_("geiger", hex_str, true),
                                _get_colored_icon_("geiger", hex_str));

          std::ostringstream tip_text;
          if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
            a_step.tree_dump(tip_text);
          } else {
            tip_text << "Double click to highlight Geiger hit "
                     << "and to dump info on terminal";
          }
          item_hit->SetTipText(tip_text.str().c_str());
        }
        // Update item text following the number of hits found
        const size_t ihit = hit_collection.size();
        std::ostringstream oss;
        oss << item_mc_tracker->GetText();
        ihit == 0 ? oss << " - no hits" : oss << " - " << ihit << " hits";
        item_mc_tracker->SetText(oss.str().c_str());
      }
    }  // end of SHOW_MC_TRACKER_HITS
  }    // end of SHOW_MC_HITS
}

void browser_tracks::_update_digitized_data() {
  // Grab event and other resources. Here nothing is constant
  // since properties will be modified here and used later
  // through 'checking' and 'double_clicking' actions:
  io::event_record &event = _server_->grab_event();

  // 'unified_digitized_data' availability:
  if (!event.has(io::UDD_LABEL)) {
    return;
  }

  auto &udd = event.grab<snemo::datamodel::unified_digitized_data>(io::UDD_LABEL);

  const options_manager &options_mgr = options_manager::get_instance();
  if (!options_mgr.get_option_flag(SHOW_DIGITIZED_HITS)) {
    return;
  }

  // Add 'unified_digitized_data' folder as sub item:
  const std::string data_bank_name = "Digitized data (" + io::UDD_LABEL + ")";
  TGListTreeItem *item_digitized_data =
      _tracks_list_box_->AddItem(_top_item_, data_bank_name.c_str(), _get_colored_icon_("ofolder"),
                                 _get_colored_icon_("folder"));
  _tracks_list_box_->OpenItem(item_digitized_data);
  item_digitized_data->SetCheckBox(false);
  item_digitized_data->SetUserData((void *)(intptr_t)++_item_id_);
  if (options_manager::get_instance().get_option_flag(DUMP_INTO_TOOLTIP)) {
    std::ostringstream tip_text;
    udd.tree_dump(tip_text);
    item_digitized_data->SetTipText(tip_text.str().c_str());
  } else {
    item_digitized_data->SetTipText("Double click to expand digitized data");
  }

  int &icheck_id = _item_id_;

	// Add digitized hits information:
  // Start with calorimeter info:
  {
    TGListTreeItem *item_calorimeter =
        _tracks_list_box_->AddItem(item_digitized_data, "Digitized calorimeter hits",
                                   _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
    item_calorimeter->SetCheckBox(false);
    item_calorimeter->SetUserData((void *)(intptr_t)++icheck_id);

    snemo::datamodel::CalorimeterDigiHitHdlCollection &dc_collection = udd.grab_calorimeter_hits();

    for (auto &it_hit : dc_collection) {
			if (not it_hit.has_data()) {
				continue;
			}
      snemo::datamodel::calorimeter_digitized_hit &a_hit = it_hit.grab();

			// Show only HT or LT hit
			const bool is_ht = a_hit.is_high_threshold();
			const bool is_lt = a_hit.is_low_threshold_only();

      // Add subsubitem:
      std::ostringstream label_hit;
			label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_hit.get_hit_id() << ": "
								// << " GID=" << it_hit->get_geom_id();
								<< "[" << snemo::datamodel::om_label(a_hit.get_geom_id()) << "]"
								<< " (" << snemo::datamodel::om_num(a_hit.get_geom_id())  << ")";
			if (is_ht)
				label_hit << "  HT flag";
			else if (is_lt)
				label_hit << "  LT flag";
			// else
			// 	label_hit << "  no threshold flag";

      TGListTreeItem *item_hit =
          _tracks_list_box_->AddItem(item_calorimeter, label_hit.str().c_str());
      item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
      _base_hit_dictionnary_[-icheck_id] = &(a_hit);
      item_hit->SetPictures(_get_colored_icon_("calorimeter", "", true),
                            _get_colored_icon_("calorimeter"));

      std::ostringstream tip_text;
      if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
				boost::property_tree::ptree poptions;
        a_hit.print_tree(tip_text, poptions);
        // a_hit.tree_dump(tip_text);
      } else {
        tip_text << "Double click to highlight calorimeter hit "
                 << "and to dump info on terminal";
      }
      item_hit->SetTipText(tip_text.str().c_str());
    }

    // Update item text following the number of hits found
    const size_t ihit = dc_collection.size();
    std::ostringstream oss;
    oss << item_calorimeter->GetText();
    ihit == 0 ? oss << " - no hits" : oss << " - " << ihit << " hits";
    item_calorimeter->SetText(oss.str().c_str());
  }  // end of calorimeter info


  // Continue with tracker info:
  {
    TGListTreeItem *item_tracker =
        _tracks_list_box_->AddItem(item_digitized_data, "Digitized tracker hits",
                                   _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
    item_tracker->SetCheckBox(false);
    item_tracker->SetUserData((void *)(intptr_t)++icheck_id);

    snemo::datamodel::TrackerDigiHitHdlCollection &dt_collection = udd.grab_tracker_hits();

    for (auto &it_hit : dt_collection) {
			if (not it_hit.has_data()) {
				continue;
			}
      snemo::datamodel::tracker_digitized_hit &a_hit = it_hit.grab();

      // Add subsubitem:
      std::ostringstream label_hit;
			label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_hit.get_hit_id() << ": "
								// << " GID=" << a_hit.get_geom_id()
								<< "[" << snemo::datamodel::gg_label(a_hit.get_geom_id()) << "]"
								<< " (" << snemo::datamodel::gg_num(a_hit.get_geom_id())  << ")"
								<< " - gg_times[" << a_hit.get_times().size() << "]";

      TGListTreeItem *item_hit = _tracks_list_box_->AddItem(item_tracker, label_hit.str().c_str(),
                                                            _get_colored_icon_("geiger", "", true),
                                                            _get_colored_icon_("geiger"));
      item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
      _base_hit_dictionnary_[-icheck_id] = &(a_hit);

      std::ostringstream tip_text;
      if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
				boost::property_tree::ptree poptions;
        a_hit.print_tree(tip_text, poptions);
        // a_hit.tree_dump(tip_text);
      } else {
        tip_text << "Double click to highlight Geiger hit "
                 << "and to dump info on terminal";
      }
      item_hit->SetTipText(tip_text.str().c_str());
    }
    // Update item text following the number of hits found
    const size_t ihit = dt_collection.size();
    std::ostringstream oss;
    oss << item_tracker->GetText();
    ihit == 0 ? oss << " - no hits" : oss << " - " << ihit << " hits";
    item_tracker->SetText(oss.str().c_str());
  }  // end of tracker info

}

void browser_tracks::_update_precalibrated_data() {
  // Grab event and other resources. Here nothing is constant
  // since properties will be modified here and used later
  // through 'checking' and 'double_clicking' actions:
  io::event_record &event = _server_->grab_event();

	// 'precalibrated_data' availability:
  if (!event.has(io::pCD_LABEL)) {
    return;
  }

  auto &pcd = event.grab<snemo::datamodel::precalibrated_data>(io::pCD_LABEL);

  const options_manager &options_mgr = options_manager::get_instance();
  if (!options_mgr.get_option_flag(SHOW_PRECALIBRATED_HITS)) {
    return;
  }

  // Add 'precalibrated_data' folder as sub item:
  const std::string data_bank_name = "Pre-calibrated data (" + io::pCD_LABEL + ")";
  TGListTreeItem *item_calibrated_data =
      _tracks_list_box_->AddItem(_top_item_, data_bank_name.c_str(), _get_colored_icon_("ofolder"),
                                 _get_colored_icon_("folder"));
  _tracks_list_box_->OpenItem(item_calibrated_data);
  item_calibrated_data->SetCheckBox(false);
  item_calibrated_data->SetUserData((void *)(intptr_t)++_item_id_);
  if (options_manager::get_instance().get_option_flag(DUMP_INTO_TOOLTIP)) {
    std::ostringstream tip_text;
    pcd.tree_dump(tip_text);
    item_calibrated_data->SetTipText(tip_text.str().c_str());
  } else {
    item_calibrated_data->SetTipText("Double click to expand calibrated data");
  }

  int &icheck_id = _item_id_;

  // Add calibrated hits information:
  // Start with calorimeter info:
  {
    TGListTreeItem *item_calorimeter =
        _tracks_list_box_->AddItem(item_calibrated_data, "Precalibrated calorimeter hits",
                                   _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
    item_calorimeter->SetCheckBox(false);
    item_calorimeter->SetUserData((void *)(intptr_t)++icheck_id);

    snemo::datamodel::PreCalibratedCalorimeterHitHdlCollection &pcc_collection = pcd.calorimeter_hits();

    for (auto &it_hit : pcc_collection) {
			if (not it_hit.has_data()) {
				continue;
			}
      snemo::datamodel::precalibrated_calorimeter_hit &a_hit = it_hit.grab();

      // Add subsubitem:
      std::ostringstream label_hit;
      label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_hit.get_hit_id() << ": "
				        // << " GID=" << a_hit.get_geom_id()
								<< "[" << snemo::datamodel::om_label(a_hit.get_geom_id()) << "]"
								<< " (" << snemo::datamodel::om_num(a_hit.get_geom_id())  << ")"
                << " - Baseline = ";
      utils::root_utilities::get_prettified_amplitude(label_hit, a_hit.get_baseline(),
																											a_hit.get_sigma_baseline());
      label_hit << " - Amplitude = ";
      utils::root_utilities::get_prettified_amplitude(label_hit, a_hit.get_amplitude(),
																											a_hit.get_sigma_amplitude());

      label_hit << " - Charge = ";
      utils::root_utilities::get_prettified_charge(label_hit, a_hit.get_charge(),
																									 a_hit.get_sigma_charge());

      // label_hit << " - Time=xxx";
      // utils::root_utilities::get_prettified_time(label_hit, a_hit.get_time(),
      //                                            a_hit.get_sigma_time());

      TGListTreeItem *item_hit =
				_tracks_list_box_->AddItem(item_calorimeter, label_hit.str().c_str());
      item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
      _base_hit_dictionnary_[-icheck_id] = &(a_hit);
      item_hit->SetPictures(_get_colored_icon_("calorimeter", "", true),
                            _get_colored_icon_("calorimeter"));

      std::ostringstream tip_text;
      if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
        boost::property_tree::ptree poptions;
        poptions.put("no_list_auxiliaries", true);
        a_hit.print_tree(tip_text, poptions);
      } else {
        tip_text << "Double click to highlight calorimeter hit "
                 << "and to dump info on terminal";
      }
      item_hit->SetTipText(tip_text.str().c_str());
    }

    // Update item text following the number of hits found
    const size_t ihit = pcc_collection.size();
    std::ostringstream oss;
    oss << item_calorimeter->GetText();
    ihit == 0 ? oss << " - no hits" : oss << " - " << ihit << " hits";
    item_calorimeter->SetText(oss.str().c_str());
  }  // end of calorimeter info


	// Continue with tracker info
  {
    TGListTreeItem *item_tracker =
        _tracks_list_box_->AddItem(item_calibrated_data, "Precalibrated tracker hits",
                                   _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
    item_tracker->SetCheckBox(false);
    item_tracker->SetUserData((void *)(intptr_t)++icheck_id);

    snemo::datamodel::PreCalibratedTrackerHitHdlCollection &pct_collection = pcd.tracker_hits();

    for (auto &it_hit : pct_collection) {
			if (not it_hit.has_data()) {
				continue;
			}
      snemo::datamodel::precalibrated_tracker_hit & a_hit = it_hit.grab();

      // Add subsubitem:
      std::ostringstream label_hit;
      label_hit.precision(3);
      label_hit.setf(std::ios::fixed, std::ios::floatfield);
      label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_hit.get_hit_id() << ": "
								// << " GID = " << a_hit.get_geom_id()
								<< "[" << snemo::datamodel::gg_label(a_hit.get_geom_id()) << "]"
								<< " (" << snemo::datamodel::gg_num(a_hit.get_geom_id())  << ")"
								<< std::setprecision(1) << std::fixed;
			if (a_hit.has_bottom_cathode_drift_time())
				label_hit << "  -  Bottom drift time = " << a_hit.get_bottom_cathode_drift_time()/CLHEP::microsecond << " us";
			else
				label_hit << "  -  Bottom drift time MISSING";

			if (a_hit.has_top_cathode_drift_time())
				label_hit << "  -  Top drift time = " << a_hit.get_top_cathode_drift_time()/CLHEP::microsecond << " us";
			else
				label_hit << "  -  Top drift time MISSING";

      TGListTreeItem *item_hit = _tracks_list_box_->AddItem(item_tracker, label_hit.str().c_str(),
                                                            _get_colored_icon_("geiger", "", true),
                                                            _get_colored_icon_("geiger"));

      item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
      _base_hit_dictionnary_[-icheck_id] = &(a_hit);

      std::ostringstream tip_text;
      if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
        boost::property_tree::ptree poptions;
        poptions.put("no_list_auxiliaries", true);
        a_hit.print_tree(tip_text, poptions);
      } else {
        tip_text << "Double click to highlight Geiger hit "
                 << "and to dump info on terminal";
      }
      item_hit->SetTipText(tip_text.str().c_str());
    }

		// Update item text following the number of hits found
    const size_t ihit = pct_collection.size();
    std::ostringstream oss;
    oss << item_tracker->GetText();
    ihit == 0 ? oss << " - no hits" : oss << " - " << ihit << " hits";
    item_tracker->SetText(oss.str().c_str());

 }  // end of tracker info

}

void browser_tracks::_update_calibrated_data() {
  // Grab event and other resources. Here nothing is constant
  // since properties will be modified here and used later
  // through 'checking' and 'double_clicking' actions:
  io::event_record &event = _server_->grab_event();

  // 'calibrated_data' availability:
  if (!event.has(io::CD_LABEL)) {
    return;
  }

  auto &cd = event.grab<snemo::datamodel::calibrated_data>(io::CD_LABEL);

  const options_manager &options_mgr = options_manager::get_instance();
  if (!options_mgr.get_option_flag(SHOW_CALIBRATED_HITS)) {
    return;
  }

  // Add 'calibrated_data' folder as sub item:
  const std::string data_bank_name = "Calibrated data (" + io::CD_LABEL + ")";
  TGListTreeItem *item_calibrated_data =
      _tracks_list_box_->AddItem(_top_item_, data_bank_name.c_str(), _get_colored_icon_("ofolder"),
                                 _get_colored_icon_("folder"));
  _tracks_list_box_->OpenItem(item_calibrated_data);
  item_calibrated_data->SetCheckBox(false);
  item_calibrated_data->SetUserData((void *)(intptr_t)++_item_id_);
  if (options_manager::get_instance().get_option_flag(DUMP_INTO_TOOLTIP)) {
    std::ostringstream tip_text;
    cd.tree_dump(tip_text);
    item_calibrated_data->SetTipText(tip_text.str().c_str());
  } else {
    item_calibrated_data->SetTipText("Double click to expand calibrated data");
  }

  int &icheck_id = _item_id_;

  // Add calibrated hits information:
  // Start with calorimeter info:
  {
    TGListTreeItem *item_calorimeter =
        _tracks_list_box_->AddItem(item_calibrated_data, "Calibrated calorimeter hits",
                                   _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
    item_calorimeter->SetCheckBox(false);
    item_calorimeter->SetUserData((void *)(intptr_t)++icheck_id);

    snemo::datamodel::CalorimeterHitHdlCollection &cc_collection = cd.calorimeter_hits();

    for (auto &it_hit : cc_collection) {
			if (not it_hit.has_data()) {
				continue;
			}
			snemo::datamodel::calibrated_calorimeter_hit &a_hit = it_hit.grab();

      std::string hex_str;
      if (a_hit.get_auxiliaries().has_key(COLOR_FLAG)) {
        a_hit.get_auxiliaries().fetch(COLOR_FLAG, hex_str);
        // TColor::GetColor(hex_str.c_str());
      }

      // Add subsubitem:
      std::ostringstream label_hit;
      label_hit.precision(3);
      label_hit.setf(std::ios::fixed, std::ios::floatfield);
      // if (a_hit.get_auxiliaries().has_key("category")) {
      //   label_hit << a_hit.get_auxiliaries().fetch_string("category") << " ";
      // }
      label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_hit.get_hit_id() << ": "
                // << " GID=" << a_hit.get_geom_id()
								<< "[" << snemo::datamodel::om_label(a_hit.get_geom_id()) << "]"
								<< " (" << snemo::datamodel::om_num(a_hit.get_geom_id())  << ")"
                << "  Energy = ";
      utils::root_utilities::get_prettified_energy(label_hit, a_hit.get_energy(),
                                                   a_hit.get_sigma_energy());
      label_hit << "  -  Time = ";
      utils::root_utilities::get_prettified_time(label_hit, a_hit.get_time(),
                                                 a_hit.get_sigma_time());

      TGListTreeItem *item_hit =
          _tracks_list_box_->AddItem(item_calorimeter, label_hit.str().c_str());
      item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
      _base_hit_dictionnary_[-icheck_id] = &(a_hit);
      item_hit->SetPictures(_get_colored_icon_("calorimeter", "", true),
                            _get_colored_icon_("calorimeter"));

      std::ostringstream tip_text;
      if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
        boost::property_tree::ptree poptions;
        poptions.put("no_list_auxiliaries", true);
        a_hit.print_tree(tip_text, poptions);
      } else {
        tip_text << "Double click to highlight calorimeter hit "
                 << "and to dump info on terminal";
      }
      item_hit->SetTipText(tip_text.str().c_str());
    }
    // Update item text following the number of hits found
    const size_t ihit = cc_collection.size();
    std::ostringstream oss;
    oss << item_calorimeter->GetText();
    ihit == 0 ? oss << " - no hits" : oss << " - " << ihit << " hits";
    item_calorimeter->SetText(oss.str().c_str());
  }  // end of calorimeter info

  // Continue with tracker info:
  {
    TGListTreeItem *item_tracker =
        _tracks_list_box_->AddItem(item_calibrated_data, "Calibrated tracker hits",
                                   _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
    item_tracker->SetCheckBox(false);
    item_tracker->SetUserData((void *)(intptr_t)++icheck_id);

    snemo::datamodel::TrackerHitHdlCollection &ct_collection = cd.tracker_hits();

    for (auto &it_hit : ct_collection) {
			if (not it_hit.has_data()) {
				continue;
			}
      snemo::datamodel::calibrated_tracker_hit & a_hit = it_hit.grab();

      // Add subsubitem:
      std::ostringstream label_hit;
      label_hit.precision(3);
      label_hit.setf(std::ios::fixed, std::ios::floatfield);
      label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_hit.get_id() << ": "
                // << " GID=" << a_hit.get_geom_id()
								<< "[" << snemo::datamodel::gg_label(a_hit.get_geom_id()) << "]"
								<< " (" << snemo::datamodel::gg_num(a_hit.get_geom_id())  << ")"
								<< std::setprecision(1) << std::fixed;

			if (datatools::is_valid(a_hit.get_r()))
				label_hit << " -  R = " << ((a_hit.get_r() < 9.95*CLHEP::mm) ? " " : "")
									<< a_hit.get_r() / CLHEP::mm << "+/-"
									<< a_hit.get_sigma_r() / CLHEP::mm << " mm";
			else
				label_hit << " -  R = UNDEFINED   ";

			if (datatools::is_valid(a_hit.get_z()))
				label_hit << " - Z = " << a_hit.get_z() / CLHEP::cm << "+/-"
									<< a_hit.get_sigma_z() / CLHEP::cm << " cm";
			else
				label_hit << " - Z = UNDEFINED   ";

			if (a_hit.is_delayed()) {
        label_hit << " - [delay = " << a_hit.get_delayed_time() / CLHEP::microsecond << " us]";
      }

      TGListTreeItem *item_hit = _tracks_list_box_->AddItem(item_tracker, label_hit.str().c_str(),
                                                            _get_colored_icon_("geiger", "", true),
                                                            _get_colored_icon_("geiger"));
      item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
      _base_hit_dictionnary_[-icheck_id] = &(a_hit);

      std::ostringstream tip_text;
      if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
        boost::property_tree::ptree poptions;
        poptions.put("no_list_auxiliaries", true);
        a_hit.print_tree(tip_text, poptions);
      } else {
        tip_text << "Double click to highlight Geiger hit "
                 << "and to dump info on terminal";
      }
      item_hit->SetTipText(tip_text.str().c_str());
    }
    // Update item text following the number of hits found
    const size_t ihit = ct_collection.size();
    std::ostringstream oss;
    oss << item_tracker->GetText();
    ihit == 0 ? oss << " - no hits" : oss << " - " << ihit << " hits";
    item_tracker->SetText(oss.str().c_str());
  }  // end of tracker info
}

void browser_tracks::_update_tracker_clustering_data() {
  // Grab event and other resources. Here nothing is constant
  // since properties will be modified here and used later
  // through 'checking' and 'double_clicking' actions:
  io::event_record &event = _server_->grab_event();

  // 'tracker_clustering_data' availability:
  if (!event.has(io::TCD_LABEL)) {
    return;
  }

  auto &tcd = event.grab<snemo::datamodel::tracker_clustering_data>(io::TCD_LABEL);

  const options_manager &options_mgr = options_manager::get_instance();
  if (!options_mgr.get_option_flag(SHOW_TRACKER_CLUSTERED_HITS)) {
    return;
  }

  // Identifiant for item dictionnary:
  int &icheck_id = _item_id_;

  // Add 'tracker_clustering_data' item:
  const std::string data_bank_name = "Tracker clustering data (" + io::TCD_LABEL + ")";
  TGListTreeItem *item_tracker_cluster =
      _tracks_list_box_->AddItem(_top_item_, data_bank_name.c_str(), _get_colored_icon_("ofolder"),
                                 _get_colored_icon_("folder"));
  item_tracker_cluster->SetCheckBox(false);
  item_tracker_cluster->SetUserData((void *)(intptr_t)++icheck_id);

  _tracks_list_box_->SetCheckMode(TGListTree::kRecursive);
  //        _tracks_list_box_->SetCheckBox(item_tracker_cluster);
  _tracks_list_box_->OpenItem(item_tracker_cluster);

  {
    std::ostringstream tip_text;
    if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
      tcd.tree_dump(tip_text);
    } else {
      tip_text << "Double click to expand tracker clustering data";
    }
    item_tracker_cluster->SetTipText(tip_text.str().c_str());
  }

  for (auto &cluster_solution : tcd.solutions()) {
		if (not cluster_solution.has_data()) {
			continue;
		}
    // Get current tracker solution:
    snemo::datamodel::tracker_clustering_solution &a_solution = cluster_solution.grab();

    // Add item:
    std::ostringstream label_solution;
    label_solution << "Solution #" << a_solution.get_solution_id() << " - "
                   << a_solution.get_unclustered_hits().size() << " unclustered hit"
                   << (a_solution.get_unclustered_hits().size() > 1 ? "s" : "");
    bool is_default = false;
    if (tcd.has_default()) {
      if (&a_solution == &(tcd.get_default())) {
        label_solution << " - default";
        is_default = true;
      }
    }

    TGListTreeItem *item_solution =
        _tracks_list_box_->AddItem(item_tracker_cluster, label_solution.str().c_str(),
                                   _get_colored_icon_("ofolder"), _get_colored_icon_("folder"));
    _tracks_list_box_->OpenItem(item_solution);
    item_solution->SetUserData((void *)(intptr_t)++icheck_id);
    item_solution->SetCheckBox(true);
    {
      // Set tooltip text
      std::ostringstream tip_text;
      a_solution.tree_dump(tip_text);
      item_solution->SetTipText(tip_text.str().c_str());
    }
    // Get solution auxiliaries:
    datatools::properties &a_auxiliaries = a_solution.get_auxiliaries();

    if (a_auxiliaries.has_key(browser_tracks::CHECKED_FLAG)) {
      item_solution->CheckItem(a_auxiliaries.has_flag(browser_tracks::CHECKED_FLAG));
    } else if (is_default) {
      a_auxiliaries.update(browser_tracks::CHECKED_FLAG, true);
    } else {
      a_auxiliaries.update(browser_tracks::CHECKED_FLAG, false);
      item_solution->Toggle();
    }

    // Update properties dictionnary:
    _properties_dictionnary_[icheck_id] = &(a_auxiliaries);

    // Get clusters stored in the current tracker solution:
    snemo::datamodel::TrackerClusterHdlCollection &clusters = a_solution.get_clusters();
    for (auto &cluster : clusters) {
			if (not cluster.has_data()) {
				continue;
			}
      // Get current tracker cluster:
      snemo::datamodel::tracker_cluster &a_cluster = cluster.grab();

      // Add subitem:
      std::ostringstream label_cluster;
      label_cluster << "Cluster #" << a_cluster.get_cluster_id() << " "
                    << "(" << a_cluster.size() << " hits) ";
      if (a_cluster.is_prompt()) {
        label_cluster << "- prompt";
      } else {
        label_cluster << "- delayed";
      }
      label_cluster << " (time = ";
      utils::root_utilities::get_prettified_time(label_cluster, a_cluster.get_cluster_time());
      label_cluster << ")";

      TGListTreeItem *item_cluster =
          _tracks_list_box_->AddItem(item_solution, label_cluster.str().c_str());
      item_cluster->SetUserData((void *)(intptr_t)++icheck_id);
      item_cluster->SetCheckBox(true);
      {
        // Set tooltip text
        std::ostringstream tip_text;
        boost::property_tree::ptree poptions;
        poptions.put("no_list_auxiliaries", true);
        a_cluster.print_tree(tip_text, poptions);
        item_cluster->SetTipText(tip_text.str().c_str());
      }
      // Get cluster auxiliaries:
      datatools::properties &aa_auxiliaries = a_cluster.grab_auxiliaries();

      if (aa_auxiliaries.has_key(browser_tracks::CHECKED_FLAG)) {
        item_cluster->CheckItem(aa_auxiliaries.has_flag(browser_tracks::CHECKED_FLAG));
      } else if (is_default) {
        aa_auxiliaries.update(browser_tracks::CHECKED_FLAG, true);
      } else {
        item_cluster->Toggle();
        aa_auxiliaries.update(browser_tracks::CHECKED_FLAG, false);
      }


      // Update base hit dictionnary:
      _base_hit_dictionnary_[icheck_id] = &(a_cluster);

      // If color is available, add a color box close to the
      // item (obsolete since xpm icon can be colorized):
      std::string hex_str;
      if (aa_auxiliaries.has_key(browser_tracks::COLOR_FLAG)) {
        aa_auxiliaries.fetch(browser_tracks::COLOR_FLAG, hex_str);
        // const size_t color = TColor::GetColor(hex_str.c_str());
        // item_cluster->SetColor(color);
      }
      item_cluster->SetPictures(_get_colored_icon_("cluster", hex_str),
                                _get_colored_icon_("cluster", hex_str));

      // Get tracker hits stored in the current tracker cluster:
      for (auto &a_gg_hit : a_cluster.hits()) {
        // Add subsubitem:
        std::ostringstream label_hit;
        label_hit.precision(3);
        label_hit.setf(std::ios::fixed, std::ios::floatfield);
        label_hit << "hit #" << std::setw(2) << std::setfill('0') << a_gg_hit->get_id() << ": "
                  << "(R, Z) = (" << a_gg_hit->get_r() / CLHEP::cm << ", "
                  << a_gg_hit->get_z() / CLHEP::cm << ") cm";

        TGListTreeItem *item_hit = _tracks_list_box_->AddItem(
            item_cluster, label_hit.str().c_str(), _get_colored_icon_("geiger", hex_str, true),
            _get_colored_icon_("geiger", hex_str));
        item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
        _base_hit_dictionnary_[-icheck_id] = &(*a_gg_hit);

        std::ostringstream tip_text;
        if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
          boost::property_tree::ptree poptions;
          poptions.put("no_list_auxiliaries", true);
          a_gg_hit->print_tree(tip_text, poptions);
        } else {
          tip_text << "Double click to highlight Geiger hit "
                   << "and to dump info on terminal";
        }
        item_hit->SetTipText(tip_text.str().c_str());
      }
    }  // end of cluster loop
  }    // end of solution loop
  _browser_->track_select();
}

void browser_tracks::_update_tracker_trajectory_data() {
  // Grab event and other resources. Here nothing is constant
  // since properties will be modified here and used later
  // through 'checking' and 'double_clicking' actions:
  io::event_record &event = _server_->grab_event();

  // 'tracker_trajectory_data' availability:
  if (!event.has(io::TTD_LABEL)) {
    return;
  }

  auto &ttd = event.grab<snemo::datamodel::tracker_trajectory_data>(io::TTD_LABEL);

  const options_manager &options_mgr = options_manager::get_instance();
  if (!options_mgr.get_option_flag(SHOW_TRACKER_TRAJECTORIES)) {
    return;
  }

  // Identifiant for item dictionnary:
  int &icheck_id = _item_id_;

  // Add 'tracker_clustering_data' item:
  const std::string data_bank_name = "Tracker trajectory data (" + io::TTD_LABEL + ")";
  TGListTreeItem *item_tracker_trajectory =
      _tracks_list_box_->AddItem(_top_item_, data_bank_name.c_str(), _get_colored_icon_("ofolder"),
                                 _get_colored_icon_("folder"));
  item_tracker_trajectory->SetCheckBox(false);
  item_tracker_trajectory->SetUserData((void *)(intptr_t)++icheck_id);

  //        _tracks_list_box_->SetCheckBox(item_tracker_cluster);
  _tracks_list_box_->OpenItem(item_tracker_trajectory);

  std::ostringstream tip_text;
  if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
    ttd.tree_dump(tip_text);
  } else {
    tip_text << "Double click to expand tracker trajectory data";
  }
  item_tracker_trajectory->SetTipText(tip_text.str().c_str());

  if (!ttd.has_solutions()) {
    return;
  }

  snemo::datamodel::TrackerTrajectorySolutionHdlCollection &trajectory_solutions =
      ttd.get_solutions();
  for (auto &trajectory_solution : trajectory_solutions) {
		if (not trajectory_solution.has_data()) {
			DT_LOG_WARNING(datatools::logger::PRIO_WARNING,
										 "Trajectory solution has no data");
			continue;
		}
    // Get current tracker solution:
    snemo::datamodel::tracker_trajectory_solution & a_solution = trajectory_solution.grab();

    // Add item:
    std::ostringstream label_solution;
    label_solution << "Solution #" << a_solution.get_solution_id() << " - "
                   << a_solution.get_trajectories().size() << " trajector"
                   << (a_solution.get_trajectories().size() > 1 ? "ies" : "y") << ", "
                   << a_solution.get_unfitted_clusters().size() << " unfitted cluster"
                   << (a_solution.get_unfitted_clusters().size() > 1 ? "s" : "");
    bool is_default = false;
    if (ttd.has_default_solution()) {
      if (&a_solution == &(ttd.get_default_solution())) {
        label_solution << " - default";
        is_default = true;
      }
    }

    TGListTreeItemStdPlus *item_solution =
        new TGListTreeItemStdPlus(label_solution.str().c_str(), this, _get_colored_icon_("ofolder"),
                                  _get_colored_icon_("folder"), true);
    _tracks_list_box_->AddItem(item_tracker_trajectory, item_solution);
    // TGListTreeItem * item_solution
    //   = _tracks_list_box_->AddItem(item_tracker_trajectory,
    //                                 label_solution.str().c_str());
    _tracks_list_box_->OpenItem(item_solution);
    item_solution->SetUserData((void *)(intptr_t)++icheck_id);

// DONT couple data model to view
// THIS IS THE ONLY PLACE PROPERTIES OF TRACKER_TRAJECTORY_SOLUTION ARE USED,
// BUT IT'S SO TIGHTLY COUPLED I CANT FIX IT WITHOUT MAJOR SURGERY
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    // Get solution auxiliaries:
    datatools::properties &a_auxiliaries = a_solution.get_auxiliaries();
#pragma GCC diagnostic pop

    if (a_auxiliaries.has_key(browser_tracks::CHECKED_FLAG)) {
      item_solution->CheckItem(a_auxiliaries.has_flag(browser_tracks::CHECKED_FLAG));
    }

    // Update properties dictionnary:
    _properties_dictionnary_[icheck_id] = &(a_auxiliaries);

    // Prepare folder for helix pattern:
    TGListTreeItem *item_helix_solution = nullptr;

    // Prepare folder for line pattern:
    TGListTreeItem *item_line_solution = nullptr;

    // Prepare folder for polyline pattern:
    TGListTreeItem *item_polyline_solution = nullptr;

    // Get trajectories stored in the current tracker trajectory solution:
    snemo::datamodel::TrackerTrajectoryHdlCollection & trajectories = a_solution.grab_trajectories();
    for (auto & thisTrajectory : trajectories) {
			if (not thisTrajectory.has_data()) {
				DT_LOG_WARNING(datatools::logger::PRIO_WARNING,
										 "Trajectory has no data");
				continue;
			}
      // Get current tracker trajectory:
      snemo::datamodel::tracker_trajectory & a_trajectory = thisTrajectory.grab();

      // Determine trajectory color by getting cluster color:
      std::string hex_str;
      if (a_trajectory.has_cluster()) {
        const snemo::datamodel::tracker_cluster & a_cluster = a_trajectory.get_cluster();
        const datatools::properties & prop = a_cluster.get_auxiliaries();
        if (prop.has_key(browser_tracks::COLOR_FLAG)) {
          prop.fetch(browser_tracks::COLOR_FLAG, hex_str);
        }
      }

      // Add subitem:
      std::ostringstream label_trajectory;
      //                label_trajectory.setf(ios::fixed, ios::floatfield);
      // bool is_default = false;
      bool is_best = false;
      //      datatools::properties & properties = a_trajectory.grab_auxiliaries();
      if (a_trajectory.get_fit_infos().has_chi2() and
          a_trajectory.get_fit_infos().has_ndof()) {
        const double chi2 = a_trajectory.get_fit_infos().get_chi2();
        const size_t ndof = a_trajectory.get_fit_infos().get_ndof();
        double pvalue = a_trajectory.get_fit_infos().has_pvalue() ?
					a_trajectory.get_fit_infos().get_pvalue() : TMath::Prob(chi2, ndof);
        // pvalue = gsl_sf_gamma_inc_Q(ndof/2., chi2/2);
        label_trajectory << " - chi2/ndf = " << std::setprecision(2) << std::fixed << chi2 << "/"
                         << std::setprecision(0) << ndof << std::setprecision(4) << std::fixed
                         << ", p = " << std::scientific << pvalue;
      }
      if (a_trajectory.get_fit_infos().has_t0()) {
        const double t0 =a_trajectory.get_fit_infos().get_t0();
        label_trajectory << std::setprecision(0) << std::fixed << ", t0 = ";
        utils::root_utilities::get_prettified_time(label_trajectory, t0);
      }
      if (a_trajectory.get_fit_infos().has_guess()) {
        label_trajectory << " (" << a_trajectory.get_fit_infos().get_guess() << ' '
                         << snemo::datamodel::to_string(a_trajectory.get_fit_infos().get_algo()) << " guess)";
      }
       if (a_trajectory.get_fit_infos().is_best()) {
        label_trajectory << " - best";
        is_best = true;
      }
      // if (properties.has_flag("default")) {
      //   label_trajectory << " - default";
      //   is_default = true;
      // }

      TGListTreeItem *item_trajectory = nullptr;
      if (a_trajectory.get_pattern().get_pattern_id() ==
          snemo::datamodel::helix_trajectory_pattern::pattern_id()) {
        // First time instantiate it
        if (item_helix_solution == nullptr) {
          item_helix_solution =
              new TGListTreeItemStdPlus("Helix trajectories", this, _get_colored_icon_("ofolder"),
                                        _get_colored_icon_("folder"), true);
          _tracks_list_box_->AddItem(item_solution, item_helix_solution);
          // _tracks_list_box_->OpenItem(item_helix_solution);
          item_helix_solution->SetUserData((void *)(intptr_t)++icheck_id);
          if (a_auxiliaries.has_key(browser_tracks::CHECKED_FLAG)) {
            item_helix_solution->CheckItem(a_auxiliaries.has_flag(browser_tracks::CHECKED_FLAG));
          }
          _properties_dictionnary_[icheck_id] = &(a_auxiliaries);
        }

        item_trajectory = _tracks_list_box_->AddItem(
            item_helix_solution, std::string("helix" + label_trajectory.str()).c_str(),
            _get_colored_icon_("helix", hex_str, true), _get_colored_icon_("helix", hex_str));
      } else if (a_trajectory.get_pattern().get_pattern_id() ==
                 snemo::datamodel::line_trajectory_pattern::pattern_id()) {
        // First time instantiate it
        if (item_line_solution == nullptr) {
          item_line_solution =
              new TGListTreeItemStdPlus("Line trajectories", this, _get_colored_icon_("ofolder"),
                                        _get_colored_icon_("folder"), true);
          _tracks_list_box_->AddItem(item_solution, item_line_solution);
          // _tracks_list_box_->OpenItem(item_line_solution);
          item_line_solution->SetUserData((void *)(intptr_t)++icheck_id);
          if (a_auxiliaries.has_key(browser_tracks::CHECKED_FLAG)) {
            item_line_solution->CheckItem(a_auxiliaries.has_flag(browser_tracks::CHECKED_FLAG));
          }
          _properties_dictionnary_[icheck_id] = &(a_auxiliaries);
        }

        item_trajectory = _tracks_list_box_->AddItem(
            item_line_solution, std::string("line" + label_trajectory.str()).c_str(),
            _get_colored_icon_("line", hex_str, true), _get_colored_icon_("line", hex_str));
      } else if (a_trajectory.get_pattern().get_pattern_id() ==
                 snemo::datamodel::polyline_trajectory_pattern::pattern_id()) {
        // First time instantiate it
        if (item_polyline_solution == nullptr) {
          const bool checked = true;
          item_polyline_solution =
              new TGListTreeItemStdPlus("Polyline trajectories", this, _get_colored_icon_("ofolder"),
                                        _get_colored_icon_("folder"), checked);
          _tracks_list_box_->AddItem(item_solution, item_polyline_solution);
          // _tracks_list_box_->OpenItem(item_line_solution);
          item_polyline_solution->SetUserData((void *)(intptr_t)++icheck_id);
          if (a_auxiliaries.has_key(browser_tracks::CHECKED_FLAG)) {
            item_polyline_solution->CheckItem(a_auxiliaries.has_flag(browser_tracks::CHECKED_FLAG));
          }
          _properties_dictionnary_[icheck_id] = &(a_auxiliaries);
        }

        item_trajectory = _tracks_list_box_->AddItem(
            item_polyline_solution, std::string("polyline" + label_trajectory.str()).c_str(),
            _get_colored_icon_("polyline", hex_str, true), _get_colored_icon_("polyline", hex_str));
      }

      if (item_trajectory == nullptr) {
        continue;
      }
      item_trajectory->SetCheckBox(true);
      if (is_default && is_best) {
        a_trajectory.grab_auxiliaries().update(browser_tracks::CHECKED_FLAG, true);
      } else {
        item_trajectory->Toggle();
        a_trajectory.grab_auxiliaries().update(browser_tracks::CHECKED_FLAG, false);
      }
      item_trajectory->SetUserData((void *)(intptr_t) - (++icheck_id));
      _base_hit_dictionnary_[-icheck_id] = &(a_trajectory);

      if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
        std::ostringstream oss;
        a_trajectory.print_tree(oss);
        item_trajectory->SetTipText(oss.str().c_str());
      } else {
        std::ostringstream message;
        message << "Double click to highlight trajectory "
                << "and to dump info on terminal";
        item_trajectory->SetTipText(message.str().c_str());
      }
    }  // end of trajectory loop

    // must done done there (after having added all item_trajectories

    if (is_default) {
      a_auxiliaries.update(browser_tracks::CHECKED_FLAG, true);
    } else {
      a_auxiliaries.update(browser_tracks::CHECKED_FLAG, false);
      if (item_helix_solution != nullptr)
        item_helix_solution->Toggle();
      if (item_line_solution != nullptr)
        item_line_solution->Toggle();
      if (item_polyline_solution != nullptr)
        item_polyline_solution->Toggle();
      item_solution->Toggle();
    }

  } // end of solution loop

	_browser_->track_select();
}

void browser_tracks::_update_particle_track_data() {
  // Grab event and other resources. Here nothing is constant
  // since properties will be modified here and used later
  // through 'checking' and 'double_clicking' actions:
  io::event_record &event = _server_->grab_event();

  // 'tracker_trajectory_data' availability:
  if (!event.has(io::PTD_LABEL)) {
    return;
  }

  auto &ptd = event.grab<snemo::datamodel::particle_track_data>(io::PTD_LABEL);

  const options_manager &options_mgr = options_manager::get_instance();
  if (!options_mgr.get_option_flag(SHOW_PARTICLE_TRACKS)) {
    return;
  }

  // Identifiant for item dictionnary:
  int &icheck_id = _item_id_;

  // Add 'tracker_clustering_data' item:
  const std::string data_bank_name = "Particle track data (" + io::PTD_LABEL + ")";
  TGListTreeItem *item_particle_track_data =
      _tracks_list_box_->AddItem(_top_item_, data_bank_name.c_str(), _get_colored_icon_("ofolder"),
                                 _get_colored_icon_("folder"));
  item_particle_track_data->SetCheckBox(false);
  item_particle_track_data->SetUserData((void *)(intptr_t)++icheck_id);
  _tracks_list_box_->OpenItem(item_particle_track_data);
  {
    std::ostringstream tip_text;
    if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
      ptd.tree_dump(tip_text);
    } else {
      tip_text << "Double click to expand particle track data";
    }
    item_particle_track_data->SetTipText(tip_text.str().c_str());
  }
  // Add unassociated calorimeter hits info
  if (ptd.hasIsolatedCalorimeters()) {
    snemo::datamodel::CalorimeterHitHdlCollection &cc_collection = ptd.isolatedCalorimeters();

    for (auto &it_hit : cc_collection) {
			if (not it_hit.has_data()) {
				continue;
			}
      snemo::datamodel::calibrated_calorimeter_hit &a_hit = it_hit.grab();

      // Add subsubitem:
      std::ostringstream label_hit;
      label_hit.precision(3);
      label_hit.setf(std::ios::fixed, std::ios::floatfield);
      label_hit << "Unassociated ";
      if (a_hit.get_auxiliaries().has_key("category")) {
        label_hit << a_hit.get_auxiliaries().fetch_string("category") << " block ";
      }
      label_hit << "hit #" << a_hit.get_hit_id() << " - E = ";
      utils::root_utilities::get_prettified_energy(label_hit, a_hit.get_energy(),
                                                   a_hit.get_sigma_energy());
      label_hit << " - t = ";
      utils::root_utilities::get_prettified_time(label_hit, a_hit.get_time(),
                                                 a_hit.get_sigma_time());

      TGListTreeItem *item_hit =
          _tracks_list_box_->AddItem(item_particle_track_data, label_hit.str().c_str());
      item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
      _base_hit_dictionnary_[-icheck_id] = &(a_hit);
      item_hit->SetPictures(_get_colored_icon_("calorimeter", "", true),
                            _get_colored_icon_("calorimeter"));

      {
        std::ostringstream tip_text;
        if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
          boost::property_tree::ptree poptions;
          poptions.put("no_list_auxiliaries", true);
          a_hit.print_tree(tip_text, poptions);
        } else {
          tip_text << "Double click to highlight calorimeter hit "
                   << "and to dump info on terminal";
        }
        item_hit->SetTipText(tip_text.str().c_str());
      }
    }
  }

  for (auto & particle : ptd.particles()) {
    // Get current particle track:
		if (not particle.has_data()) {
			continue;
		}
    snemo::datamodel::particle_track & a_particle = particle.grab();

    // Add item:
    std::string hex_str;
    size_t item_color = 0;
    std::ostringstream label_particle;
    label_particle << "Particle #" << a_particle.get_track_id();
    if (a_particle.has_trajectory()) {
      if (a_particle.get_trajectory().has_cluster()) {
        label_particle << " (cluster #" << a_particle.get_trajectory().get_cluster().get_hit_id() << ")";
        const datatools::properties & prop = a_particle.get_trajectory().get_cluster().get_auxiliaries();
        if (prop.has_key(browser_tracks::COLOR_FLAG)) {
          prop.fetch(browser_tracks::COLOR_FLAG, hex_str);
        }
      }
    }
    if (a_particle.get_charge() == snemo::datamodel::particle_track::CHARGE_NEUTRAL) {
      label_particle << " - neutral charged particle";
      item_color = style_manager::get_instance().get_particle_color("gamma");
    } else if (a_particle.get_charge() == snemo::datamodel::particle_track::CHARGE_NEGATIVE) {
      label_particle << " - negative charged particle";
      item_color = style_manager::get_instance().get_particle_color("electron");
    } else if (a_particle.get_charge() == snemo::datamodel::particle_track::CHARGE_POSITIVE) {
      label_particle << " - positive charged particle";
      item_color = style_manager::get_instance().get_particle_color("positron");
    } else if (a_particle.get_charge() == snemo::datamodel::particle_track::CHARGE_UNDEFINED) {
      label_particle << " - undefined charged particle";
      item_color = style_manager::get_instance().get_particle_color("alpha");
    }
    // Get particle auxiliaries:
    datatools::properties & a_auxiliaries = a_particle.grab_auxiliaries();
    // item_color = utils::root_utilities::get_fade_color_from(item_color, 0.5);
    if (hex_str.empty())
      hex_str = utils::root_utilities::get_hex_color(item_color);
    if (a_auxiliaries.has_key(browser_tracks::COLOR_FLAG)) {
      a_auxiliaries.fetch(browser_tracks::COLOR_FLAG, hex_str);
    }

    TGListTreeItem *item_particle =
        _tracks_list_box_->AddItem(item_particle_track_data, label_particle.str().c_str());
    item_particle->SetPictures(_get_colored_icon_("track", hex_str),
                               _get_colored_icon_("track", hex_str));
    item_particle->SetUserData((void *)(intptr_t) - (++icheck_id));
    item_particle->SetCheckBox(true);
    item_particle->SetOpen(true);
    {
      // Set tooltip text
      std::ostringstream tip_text;
      a_particle.tree_dump(tip_text);
      item_particle->SetTipText(tip_text.str().c_str());
    }
    if (a_auxiliaries.has_key(browser_tracks::CHECKED_FLAG)) {
      item_particle->CheckItem(a_auxiliaries.has_flag(browser_tracks::CHECKED_FLAG));
    }

    // Update base hit dictionnary:
    _base_hit_dictionnary_[-icheck_id] = &(a_particle);

    // Update property dictionnary:
    _properties_dictionnary_[-icheck_id] = &(a_auxiliaries);

    // Get associated vertices
    if (a_particle.has_vertices()) {
      snemo::datamodel::VertexHdlCollection & vertices = a_particle.get_vertices();
      for (auto & a_vertex : vertices) {
        geomtools::blur_spot & a_spot = a_vertex->get_spot();
        std::ostringstream label;
        label << "Vertex ";
        if (a_vertex->is_on_source_foil()) {
          label << "on source foil - ";
        } else if (a_vertex->is_on_main_calorimeter()) {
          label << "on main calorimeter wall - ";
        } else if (a_vertex->is_on_x_calorimeter()) {
          label << "on X-calorimeter wall - ";
        } else if (a_vertex->is_on_gamma_veto()) {
          label << "on gamma veto - ";
        } else if (a_vertex->is_on_wire()) {
          label << "on wire - ";
        } else if (a_vertex->is_on_source_foil()) {
          label << "on foil - ";
        } else if (a_vertex->is_on_calibration_source()) {
          label << "on calibration source - ";
        } else if (a_vertex->is_on_source_gap()) {
          label << "in source gap - ";
        } else if (a_vertex->is_in_gas()) {
          label << "in tracker gas - ";
				} else if (a_vertex->is_on_reference_source_plane()) {
          label << "on reference source plane - ";
        } else {
          label << "unknown part of the detector - ";
        }
        label << "(x, y, z) = ";
        label.precision(3);
        label.setf(std::ios::fixed, std::ios::floatfield);
        label << a_spot.get_position() / CLHEP::mm << " mm";
        TGListTreeItem *item_vertex = _tracks_list_box_->AddItem(
            item_particle, label.str().c_str(), _get_colored_icon_("vertex", hex_str, true),
            _get_colored_icon_("vertex", hex_str));
        item_vertex->SetCheckBox(false);
        item_vertex->SetUserData((void *)(intptr_t) - (++icheck_id));
        // Update properties dictionnary:
        _properties_dictionnary_[-icheck_id] = &(a_vertex->grab_auxiliaries());
        {
          std::ostringstream tip_text;
          if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
            // tip_text << "Vertex GID=" << a_vertex->get_geom_id();
            a_vertex->print_tree(tip_text);
          } else {
            tip_text << "Double click to highlight vertex position "
                     << "and to dump info on terminal";
          }
          item_vertex->SetTipText(tip_text.str().c_str());
        }
      } // end of vertex list
    } // end of vertex check

    // Get associated calorimeter
    if (a_particle.has_associated_calorimeter_hits()) {
      snemo::datamodel::CalorimeterHitHdlCollection &cc_collection =
          a_particle.get_associated_calorimeter_hits();

      for (auto & it_hit : cc_collection) {
				if (not it_hit.has_data()) {
					continue;
				}
        snemo::datamodel::calibrated_calorimeter_hit &a_hit = it_hit.grab();

        // Add subsubitem:
        std::ostringstream label_hit;
        label_hit.precision(3);
        label_hit.setf(std::ios::fixed, std::ios::floatfield);
        if (a_hit.get_auxiliaries().has_key("category")) {
          label_hit << a_hit.get_auxiliaries().fetch_string("category") << " ";
        }
        label_hit << "hit #" << a_hit.get_hit_id() << ": "
                  << "[" << snemo::datamodel::om_label(a_hit.get_geom_id()) << "]"
                  << " (" << snemo::datamodel::om_num(a_hit.get_geom_id())  << ")"
                  << "  Energy = ";
        utils::root_utilities::get_prettified_energy(label_hit, a_hit.get_energy(),
                                                     a_hit.get_sigma_energy());
        label_hit << " - Time = ";
        utils::root_utilities::get_prettified_time(label_hit, a_hit.get_time(),
                                                   a_hit.get_sigma_time());

        TGListTreeItem *item_hit =
            _tracks_list_box_->AddItem(item_particle, label_hit.str().c_str(),
                                       _get_colored_icon_("calorimeter", hex_str, true),
                                       _get_colored_icon_("calorimeter", hex_str));
        item_hit->SetUserData((void *)(intptr_t) - (++icheck_id));
        _base_hit_dictionnary_[-icheck_id] = &(a_hit);

        std::ostringstream tip_text;
        if (options_mgr.get_option_flag(DUMP_INTO_TOOLTIP)) {
          boost::property_tree::ptree poptions;
          poptions.put("no_list_auxiliaries", true);
          a_hit.print_tree(tip_text, poptions);
        } else {
          tip_text << "Double click to highlight calorimeter hit "
                   << "and to dump info on terminal";
        }
        item_hit->SetTipText(tip_text.str().c_str());
      }  // end of associated calorimeter hits
    }    // end of calorimeter hits check
  }      // end of particle loop
}

datatools::properties *browser_tracks::get_item_properties(const int id_) {
  // Search in which dictionnary the item comes from:
  datatools::properties *properties = nullptr;
  {
    // First looking in 'properties' dictionnary:
    auto found = _properties_dictionnary_.find(id_);

    if (found != _properties_dictionnary_.end()) {
      properties = found->second;
    }
  }

  {
    // Then looking in 'base_hit' dictionnary:
    auto found = _base_hit_dictionnary_.find(id_);

    if (found != _base_hit_dictionnary_.end()) {
      properties = &(found->second->grab_auxiliaries());
    }
  }
  return properties;
}

geomtools::base_hit *browser_tracks::get_base_hit(const int id_) {
  // First looking in 'properties' dictionnary:
  auto found = _base_hit_dictionnary_.find(id_);

  if (found != _base_hit_dictionnary_.end()) {
    return found->second;
  }

  return nullptr;
}

void browser_tracks::item_checked(TObject *object_, bool is_checked_) {
  const int i = (intptr_t)object_;

  // Search in which dictionnary the item comes from:
  datatools::properties *properties = get_item_properties(i);

  // Non referenced item id:
  if (properties == nullptr) {
    return;
  }

  properties->update(CHECKED_FLAG, is_checked_);

  _browser_->track_select();
}

void browser_tracks::item_selected(TGListTreeItem *item_, int /*button_*/) {
  const int i = (intptr_t)item_->GetUserData();

  // Positive id means nothing to do:
  if (i > 0) {
    return;
  }

  // Search in which dictionnary the item comes from:
  datatools::properties *properties = get_item_properties(i);
  // Non referenced item id:
  if (properties == nullptr) {
    return;
  }

  properties->update(HIGHLIGHT_FLAG, !properties->has_flag(HIGHLIGHT_FLAG));

  if (options_manager::get_instance().get_option_flag(DUMP_INTO_TERMINAL)) {
    // Dump info on terminal
    geomtools::base_hit *bh = get_base_hit(i);

    if (bh != nullptr) {
      bh->dump();
    }
  }

  _browser_->track_select();
}

const TGPicture *browser_tracks::_get_colored_icon_(const std::string &icon_type_,
                                                    const std::string &hex_color_,
                                                    const bool reverse_color_) {
  // xpm image are defined in browser_icons.h file
  //
  // Build icon name and look inside icon dictionnary:
  const std::string icon_name = icon_type_ + hex_color_ + (reverse_color_ ? "reverse" : "");

  std::map<std::string, const TGPicture *>::const_iterator found = _icons_.find(icon_name);

  if (found != _icons_.end()) {
    return found->second;
  }

  // Otherwise create new entry:
  const char **xpm = nullptr;
  if (icon_type_ == "vertex") {
    xpm = xpm_vertex;
  } else if (icon_type_ == "calorimeter") {
    xpm = xpm_calorimeter;
  } else if (icon_type_ == "geiger") {
    xpm = xpm_geiger;
  } else if (icon_type_ == "cluster") {
    xpm = xpm_cluster;
  } else if (icon_type_ == "helix") {
    xpm = xpm_helix;
  } else if (icon_type_ == "line") {
    xpm = xpm_line;
  } else if (icon_type_ == "polyline") {
    xpm = xpm_polyline;
  } else if (icon_type_ == "step") {
    xpm = xpm_step;
  } else if (icon_type_ == "track") {
    xpm = xpm_track;
  } else if (icon_type_ == "flag") {
    xpm = xpm_flag;
  } else if (icon_type_ == "folder") {
    xpm = xpm_folder;
  } else if (icon_type_ == "ofolder") {
    xpm = xpm_ofolder;
  } else {
    return nullptr;
  }

  // Change color:
  if (icon_type_ != "folder" && icon_type_ != "ofolder") {
    std::string color = "#303030";
    if (!hex_color_.empty()) {
      color = hex_color_;
    }
    if (reverse_color_) {
      const std::string bg = ". c " + color;
      xpm[1] = bg.c_str();
      xpm[2] = "# c None";
    } else {
      const std::string fg = "# c " + color;
      xpm[1] = ". c None";
      xpm[2] = fg.c_str();
    }
  }

  // Create a picture from the XPM data:
  TGPicturePool *picpool = gClient->GetResourcePool()->GetPicturePool();
  const TGPicture *iconpic = picpool->GetPicture(icon_name.c_str(), const_cast<char **>(xpm));

  // Add new picture to dictionnary:
  _icons_[icon_name] = iconpic;

  return iconpic;
}

} // end of namespace view

} // end of namespace visualization

} // end of namespace snemo

/*
** Local Variables: --
** mode: c++ --
** c-file-style: "gnu" --
** tab-width: 2 --
** End: --
*/
