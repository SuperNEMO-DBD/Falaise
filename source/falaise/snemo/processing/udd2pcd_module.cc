// -*- mode: c++ ; -*-
/// \file falaise/snemo/processing/udd2pcd_module.cc

// Ourselves:
#include "udd2pcd_module.h"

// Standard library:
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

// Third party:
// - Bayeux/datatools:
#include <datatools/service_manager.h>
#include <datatools/utils.h>
// - Bayeux/geomtools:
#include <geomtools/geometry_service.h>
#include <geomtools/manager.h>
// - Bayeux/mctools:
#include <mctools/utils.h>
// - ROOT
#include "TCanvas.h"
#include "TFile.h"
#include "TLine.h"
#include "TH1F.h"
#include "TH2F.h"
#include "TROOT.h"
#include "TStyle.h"
#include "TTree.h"

// This project:
#include <falaise/property_set.h>
#include <falaise/quantity.h>
#include <falaise/snemo/datamodels/data_model.h>
#include <falaise/snemo/datamodels/event_header.h>
#include <falaise/snemo/datamodels/unified_digitized_data.h>
#include <falaise/snemo/datamodels/precalibrated_data.h>
#include <falaise/snemo/datamodels/clusterized_precalibrated_data.h>
#include <falaise/snemo/datamodels/geomid_utils.h>
#include <falaise/snemo/services/services.h>

namespace snemo {

  namespace processing {

    // Registration instantiation macro :
    DPP_MODULE_REGISTRATION_IMPLEMENT(udd2pcd_module,
                                      "snemo::processing::udd2pcd_module")

    void udd2pcd_module::initialize(const datatools::properties& ps,
                                    datatools::service_manager& /*unused*/,
                                    dpp::module_handle_dict_type& /*unused*/) {

      DT_THROW_IF(is_initialized(), std::logic_error,
                  "Module '" << get_name() << "' is already initialized ! ");

      this->base_module::_common_initialize(ps);
      falaise::property_set fps{ps};

      _udd_input_tag_  = fps.get<std::string>("UDD_label", snedm::labels::unified_digitized_data());
      _pcd_output_tag_ = fps.get<std::string>("pCD_label", snedm::labels::precalibrated_data());
      _cpcd_output_tag_ = fps.get<std::string>("CpCD_label", snedm::labels::clusterized_precalibrated_data());

      // prepare parent/children tags
      _udd_parent_tag_ = _udd_input_tag_ + ".parent";
      _pcd_children_tag_ = _pcd_output_tag_ + ".children";

      // processing end time
      _udd2pcd_end_time_ = fps.get<falaise::time_t>("udd2pcd_end_time", {0, "s"})();
      _udd2pcd_end_time_reached_ = false;

      // Configure calorimeter pre-calibration method

      // general parameters
      _calo_adc2volt_ = fps.get<double>("calo.adc2volt", 2.5/4096.0) * CLHEP::volt;
      _calo_sampling_period_ = fps.get<falaise::time_t>("calo.sampling_period", {0.390625, "ns"})();
      _calo_postrigger_time_ = fps.get<falaise::time_t>("calo.post_trigger", {250.0, "ns"})();
      _calo_discard_empty_waveform_ = fps.get<bool>("calo.discard_empty_waveform", true);
      _calo_discard_waveform_ = fps.get<bool>("calo.discard_waveform", false);

      _calo_save_waveform_ = fps.get<bool>("calo.save_waveform", false);
      _calo_save_waveform_path_ = fps.get<std::string>("calo.save_waveform_path", "./");
      _calo_save_waveform_format_ = fps.get<std::string>("calo.save_waveform_format", "png");

      std::string udd2pcd_calo_method_label = fps.get<std::string>("calo.method", "fwmeas");
      if (udd2pcd_calo_method_label == "fwmeas") {
        _calo_pcd_algo_ = ALGO_CALO_FWMEASUREMENT;
      } else if (udd2pcd_calo_method_label == "swmeas") {
        _calo_pcd_algo_ = ALGO_CALO_SWMEASUREMENT;
      } else {
        DT_LOG_ERROR(get_logging_priority(), "udd2pcd calo method '" << udd2pcd_calo_method_label << "' not recognised");
        _calo_pcd_algo_ = ALGO_CALO_FWMEASUREMENT;
      }

      // swmeas parameters configuration
      // - baseline measurement
      _calo_subtract_pedestal_ = fps.get<bool>("calo.swmeas.baseline.subtract_pedestal", false);
      _calo_pedestal_database_ = fps.get<std::string>("calo.swmeas.baseline.pedestal_database", "");
      _calo_baseline_nsamples_ = fps.get<int>("calo.swmeas.baseline.nsamples", 16);
      _calo_baseline_rms_max_  = fps.get<double>("calo.swmeas.baseline.rms_max_mv", 1.5) * 1E-3 * CLHEP::volt;
      // - amplitude threshold
      _calo_apply_threshold_    = fps.get<bool>("calo.swmeas.amplitude.apply_threshold", false);
      _calo_default_threshold_  = fps.get<double>("calo.swmeas.amplitude.default_threshold_mv", 0.0) * 1E-3 * CLHEP::volt;
      _calo_threshold_database_ = fps.get<std::string>("calo.swmeas.amplitude.threshold_database", "");
      // - charge measurement
      _calo_charge_nsamples_             = fps.get<int>("calo.swmeas.charge.nsamples", 992);
      _calo_charge_nsamples_before_peak_ = fps.get<int>("calo.swmeas.charge.nsamples_before_peak", 64);
      _calo_charge_nsamples_before_cfd_  = fps.get<int>("calo.swmeas.charge.nsamples_before_cfd", 0); // 24
      _calo_charge_sample_max_           = fps.get<int>("calo.swmeas.charge.sample_max", 984);
      // - time measurement
      _calo_time_cfd_ratio_ = fps.get<double>("calo.swmeas.time.cfd_ratio", 4./16.);

      DT_LOG_NOTICE(get_logging_priority(), "calorimeter udd2pcd firmware measurement configuration:");
      DT_LOG_NOTICE(get_logging_priority(), "|- adc2volt          = " << _calo_adc2volt_/(1E-3*CLHEP::volt) << " mV/tick");
      DT_LOG_NOTICE(get_logging_priority(), "|- sampling period   = " << _calo_sampling_period_/(CLHEP::nanosecond) << " ns");
      DT_LOG_NOTICE(get_logging_priority(), "|- post trigger time = " << _calo_postrigger_time_/(CLHEP::nanosecond) << " ns");
      DT_LOG_NOTICE(get_logging_priority(), "|- baseline nsamples = " << _calo_baseline_nsamples_);
      DT_LOG_NOTICE(get_logging_priority(), "|  |- RMS max        = " << _calo_baseline_rms_max_/(1E-3*CLHEP::volt) << " mV");
      DT_LOG_NOTICE(get_logging_priority(), "|  `- subt. pedestal = " << _calo_subtract_pedestal_);

      if (!_calo_pedestal_database_.empty()) {
	datatools::fetch_path_with_env(_calo_pedestal_database_);
	DT_THROW_IF(not std::filesystem::exists(_calo_pedestal_database_), std::runtime_error, "no pedestal database file " << _calo_pedestal_database_);
	int nb_entries = this->parse_calo_pedestal_database(_calo_pedestal_database_);
	DT_LOG_NOTICE(get_logging_priority(), "|- pedestal database = " << _calo_pedestal_database_);
	DT_LOG_NOTICE(get_logging_priority(), "|  `- " << nb_entries << " entries parsed");
      }

      if (_calo_apply_threshold_) {

	// initialize vector storage
	_calo_threshold_.reserve(712);
	for (int om=0; om<712; om++)
	  _calo_threshold_.push_back(_calo_default_threshold_);

	if (!_calo_threshold_database_.empty()) {
	  datatools::fetch_path_with_env(_calo_threshold_database_);
	  DT_THROW_IF(not std::filesystem::exists(_calo_threshold_database_), std::runtime_error, "no threshold database file " << _calo_pedestal_database_);
	  int nb_entries = this->parse_calo_threshold_database(_calo_threshold_database_);
	  DT_LOG_NOTICE(get_logging_priority(), "|- threshold database = " << _calo_threshold_database_);
	  DT_LOG_NOTICE(get_logging_priority(), "|  `- " << nb_entries << " entries parsed");
	}
      }

      DT_LOG_NOTICE(get_logging_priority(), "|- charge nsamples     = " << _calo_charge_nsamples_);
      if (_calo_charge_nsamples_before_cfd_ == 0) {
	DT_LOG_NOTICE(get_logging_priority(), "|  `- samples pre-peak = " << _calo_charge_nsamples_before_peak_);
      } else {
	DT_LOG_NOTICE(get_logging_priority(), "|  `- samples pre-cfd  = " << _calo_charge_nsamples_before_cfd_);
      }
      DT_LOG_NOTICE(get_logging_priority(), "|- charge samples max  = " << _calo_charge_sample_max_);
      DT_LOG_NOTICE(get_logging_priority(), "`- time cfd ratio = " << _calo_time_cfd_ratio_);

      // Configure tracker pre-calibration method

      std::string udd2pcd_tracker_method_label = fps.get<std::string>("tracker.method", "");

      if (udd2pcd_tracker_method_label == "basic_cluster") {

        _tracker_pcd_algo_ = ALGO_TRACKER_BASIC_CLUSTER;
        _tracker_basic_cluster_radius_threshold_ = fps.get<double>("tracker.basic_cluster.radius_threshold", 3.0);
        _tracker_basic_cluster_deltat_threshold_ = fps.get<falaise::time_t>("tracker.basic_cluster.deltat_threshold", {10.0, "us"})();
        _tracker_basic_cluster_deltat_calo_min_ = fps.get<falaise::time_t>("tracker.basic_cluster.deltat_calo_min", {-0.22, "us"})();
        _tracker_basic_cluster_deltat_calo_max_ = fps.get<falaise::time_t>("tracker.basic_cluster.deltat_calo_max", {5.00, "us"})();

	_tracker_basic_cluster_reference_calo_amplitude_threshold_ = \
	  fps.get<double>("tracker.basic_cluster.reference_calo_amplitude_threshold_mv", -10.0) * 1E-3 * CLHEP::volt;

	_tracker_cathode_drift_time_max_ = fps.get<falaise::time_t>("tracker.cathode_drift_time_max_us", {100.0, "us"})();

        DT_LOG_NOTICE(get_logging_priority(), "tracker precalibration method = '" << udd2pcd_tracker_method_label << "'");
        DT_LOG_NOTICE(get_logging_priority(), "|- cluster radius threshold = " << _tracker_basic_cluster_radius_threshold_);
        DT_LOG_NOTICE(get_logging_priority(), "|- cluster deltat threshold = " << _tracker_basic_cluster_deltat_threshold_/CLHEP::microsecond << " us");
        DT_LOG_NOTICE(get_logging_priority(), "|- cluster calo deltat min  = " << _tracker_basic_cluster_deltat_calo_min_/CLHEP::microsecond << " us");
        DT_LOG_NOTICE(get_logging_priority(), "`- cluster calo deltat max  = " << _tracker_basic_cluster_deltat_calo_max_/CLHEP::microsecond << " us");

      } else if (udd2pcd_tracker_method_label == "none") {
        _tracker_pcd_algo_ = ALGO_TRACKER_NONE;

      } else {

	DT_LOG_ERROR(get_logging_priority(), "udd2pcd tracker method '" << udd2pcd_tracker_method_label << "' not recognised");
	_tracker_pcd_algo_ = ALGO_TRACKER_NONE;

      }

      // Configure output file
      _output_filename_ = fps.get<std::string>("root_filename", "");

      if (!_output_filename_.empty()) {
	datatools::fetch_path_with_env(_output_filename_);
	_output_file_ = new TFile (_output_filename_.c_str(), "RECREATE");
      } else gROOT->cd();

      _udd_tree_ = new TTree (Form("udd_tree_%s",_pcd_output_tag_.c_str()), "");
      memset(&_udd_tree_data_, 0, sizeof(_udd_tree_data_));

      // event histograms
      _time_width_histo_ = new TH1F (Form("time_width_histo_%s",_pcd_output_tag_.c_str()), ";Event time width (ms);", 1000, 0, 10);

      // pedestal histograms
      memset(_calo_pedestal_sum_, 0, sizeof(_calo_pedestal_sum_));
      memset(_calo_pedestal_stats_, 0, sizeof(_calo_pedestal_stats_));
      _calo_pedestal_histo_ = new TH2F (Form("calo_pedestal_histo_%s",_pcd_output_tag_.c_str()), ";OM;", 712, 0, 712, 1024, 0, 1024);
      _calo_pedestal_sum_histo_ = new TH2F (Form("calo_pedestal_sum_histo_%s",_pcd_output_tag_.c_str()), ";OM;", 712, 0, 712, 1024, 0, 1024);
      _calo_pedestal_stats_histo_ = new TH2F (Form("calo_pedestal_stats_histo_%s",_pcd_output_tag_.c_str()), ";OM;", 712, 0, 712, 1024, 0, 1024);

      // baseline histograms
      if (_calo_subtract_pedestal_)
	_calo_baseline_mean_ = new TH2F (Form("calo_baseline_mean_%s",_pcd_output_tag_.c_str()), ";OM;Baseline MEAN (mV)", 712, 0, 712, 500, -10, 10);
      else
	_calo_baseline_mean_ = new TH2F (Form("calo_baseline_mean_%s",_pcd_output_tag_.c_str()), ";OM;Baseline MEAN (mV)", 712, 0, 712, 500, 890, 940);
      _calo_baseline_rms_ = new TH2F (Form("calo_baseline_rms_%s",_pcd_output_tag_.c_str()), ";OM;Baseline RMS (mV)", 712, 0, 712, 1000, 0, 10);

      // amplitude/charge spectra (range is corresponding to about 0-5 MeV)
      _calo_amplitude_spectrum_ = new TH2F (Form("calo_amplitude_spectrum_%s",_pcd_output_tag_.c_str()), ";OM;Amplitude (mV)", 712, 0, 712, 1000, 0, 1000);
      _calo_charge_spectrum_ = new TH2F (Form("calo_charge_spectrum_%s",_pcd_output_tag_.c_str()), ";OM;Charge (nV.s)", 712, 0, 712, 1000, 0, 25);

      // tracker histogram
      _tracker_cell_ppt_ = new TH2F (Form("tracker_cell_ppt_%s",_pcd_output_tag_.c_str()), ";Cell;PPT (us)", 2034, 0, 2034, 200, 0, 100);
      _tracker_ppt_monitor_ = new TH2F (Form("tracker_ppt_monitor_%s",_pcd_output_tag_.c_str()), ";Event time (second);PPT (us)", 16*10, 0, 16*3600, 100, 40, 90);

      // cluster histogram
      _deltat_cluster_calo_ = new TH2F (Form("deltat_cluster_calo_%s",_pcd_output_tag_.c_str()), ";OM;#DeltaT cluster-calo (us);", 712, 0, 712, 1500, -10, 10);

      // clusterized hits
      _clusterized_calo_hits_ = new TH1F (Form("clusterized_calo_hits_%s",_pcd_output_tag_.c_str()), ";OM;", 712, 0, 712);
      _clusterized_calo_amplitude_spectrum_ = new TH2F (Form("clusterized_calo_amplitude_spectrum_%s",_pcd_output_tag_.c_str()), ";OM;Amplitude (mV)", 712, 0, 712, 1000, 0, 1000);
      _clusterized_calo_charge_spectrum_ = new TH2F (Form("clusterized_calo_charge_spectrum_%s",_pcd_output_tag_.c_str()), ";OM;Charge (nV.s)", 712, 0, 712, 1000, 0, 25);
      _clusterized_anode_hits_ = new TH1F (Form("clusterized_anode_hits_%s",_pcd_output_tag_.c_str()), ";Cell;Anode hits", 2034, 0, 2034);
      _clusterized_both_cathode_hits_ = new TH1F (Form("clusterized_both_cathode_hits_%s",_pcd_output_tag_.c_str()), ";Cell;Both cathode hits", 2034, 0, 2034);
      _clusterized_bottom_cathode_hits_ = new TH1F (Form("clusterized_bottom_cathode_hits_%s",_pcd_output_tag_.c_str()), ";Cell;Bottom cathode hits", 2034, 0, 2034);
      _clusterized_top_cathode_hits_ = new TH1F (Form("clusterized_top_cathode_hits_%s",_pcd_output_tag_.c_str()), ";Cell;Top cathode hits", 2034, 0, 2034);

      this->base_module::_set_initialized(true);
    }

    void udd2pcd_module::reset() { this->base_module::_set_initialized(false); }

    void udd2pcd_module::finalize() {

      if (!_output_filename_.empty()) {

	_output_file_->cd();

	_udd_tree_data_.run_number = _current_event_id_.get_run_number();
	_udd_tree_data_.run_duration = _udd_tree_data_.last_event_time - _udd_tree_data_.first_event_time;
	_udd_tree_data_.run_duration /= CLHEP::second;

	_udd_tree_->Branch("run_number",   &_udd_tree_data_.run_number);
	_udd_tree_->Branch("nb_events",    &_udd_tree_data_.nb_events);
	_udd_tree_->Branch("nb_triggers",  &_udd_tree_data_.nb_triggers);
	_udd_tree_->Branch("nb_caraco",    &_udd_tree_data_.nb_caraco);
	_udd_tree_->Branch("nb_ape",       &_udd_tree_data_.nb_ape);
	_udd_tree_->Branch("nb_dave",      &_udd_tree_data_.nb_dave);
	_udd_tree_->Branch("run_start",    &_udd_tree_data_.run_start);
	_udd_tree_->Branch("run_duration", &_udd_tree_data_.run_duration);
	_udd_tree_->Fill();

	_udd_tree_->Write("udd_tree", TObject::kOverwrite);

	_time_width_histo_->Write("time_width_histo", TObject::kOverwrite);

	for (int om=0; om<712; om++)
	  for (int cell=0; cell<1024; cell++)
	    if (_calo_pedestal_stats_[om][cell] != 0) {
	      _calo_pedestal_histo_->SetBinContent(1+om, 1+cell, _calo_pedestal_sum_[om][cell]/_calo_pedestal_stats_[om][cell]);
	      _calo_pedestal_sum_histo_->SetBinContent(1+om, 1+cell, _calo_pedestal_sum_[om][cell]);
	      _calo_pedestal_stats_histo_->SetBinContent(1+om, 1+cell, _calo_pedestal_stats_[om][cell]);
	    }

	_calo_pedestal_histo_->Write("calo_pedestal_histo", TObject::kOverwrite);
	_calo_pedestal_sum_histo_->Write("calo_pedestal_sum_histo", TObject::kOverwrite);
	_calo_pedestal_stats_histo_->Write("calo_pedestal_stats_histo", TObject::kOverwrite);

	_calo_baseline_mean_->Write("calo_baseline_mean", TObject::kOverwrite);
	_calo_baseline_rms_->Write("calo_baseline_rms", TObject::kOverwrite);
	_calo_amplitude_spectrum_->Write("calo_amplitude_spectrum", TObject::kOverwrite);
	_calo_charge_spectrum_->Write("calo_charge_spectrum", TObject::kOverwrite);

	_tracker_cell_ppt_->Write("tracker_cell_ppt", TObject::kOverwrite);
	_tracker_ppt_monitor_->Write("tracker_ppt_monitor", TObject::kOverwrite);

	_deltat_cluster_calo_->Write("deltat_cluster_calo", TObject::kOverwrite);
	_clusterized_calo_hits_->Write("clusterized_calo_hits", TObject::kOverwrite);
	_clusterized_calo_amplitude_spectrum_->Write("clusterized_calo_amplitude_spectrum", TObject::kOverwrite);
	_clusterized_calo_charge_spectrum_->Write("clusterized_calo_charge_spectrum", TObject::kOverwrite);
	_clusterized_anode_hits_->Write("clusterized_anode_hits", TObject::kOverwrite);
	_clusterized_both_cathode_hits_->Write("clusterized_both_cathode_hits", TObject::kOverwrite);
	_clusterized_bottom_cathode_hits_->Write("clusterized_bottom_cathode_hits", TObject::kOverwrite);
	_clusterized_top_cathode_hits_->Write("clusterized_top_cathode_hits", TObject::kOverwrite);

	_output_file_->Close();
      }

      this->base_module::_set_initialized(false);

    }

    // Parse calorimeter pedestal database
    int udd2pcd_module::parse_calo_pedestal_database(std::string database_path_) {

      // initialize vector of vector storage
      _calo_pedestal_.reserve(712);

      std::vector<double> dummy_pedestal (1024, 0);

      for (int om=0; om<712; om++)
	_calo_pedestal_.push_back(dummy_pedestal);

      // parse database file

      int nb_entries = 0;
      std::ifstream database_file (database_path_.c_str());

      std::string a_line;

      while (std::getline(database_file, a_line)) {

	// skip comment-like line
	if (a_line[0] == '#')
	  continue;

	std::stringstream a_stream (a_line);

	int an_om_num;
	a_stream >> an_om_num;

	if ((an_om_num < 0) || (an_om_num >= 712)) {
	  DT_LOG_WARNING(get_logging_priority(), "om_num out of range (" << an_om_num << ")");
	  continue;
	}

	int nb_samples = 0;

	while (a_stream >> _calo_pedestal_[an_om_num][nb_samples])
	  nb_samples++;

	if (nb_samples != 1024)
	  DT_LOG_ERROR(get_logging_priority(), nb_samples << " pedestal samples (!= 1024) for OM " << an_om_num);

	nb_entries++;

      } // while getline

      return nb_entries;
    }

    // Parse calorimeter amplitude threshold database
    int udd2pcd_module::parse_calo_threshold_database(std::string database_path_) {

      // parse database file

      int nb_entries = 0;
      std::ifstream database_file (database_path_.c_str());

      std::string a_line;

      while (std::getline(database_file, a_line)) {

	// skip comment-like line
	if (a_line[0] == '#')
	  continue;

	std::stringstream a_stream (a_line);

	int an_om_num;
	double a_threshold;
	a_stream >> an_om_num >> a_threshold;

	if ((an_om_num < 0) || (an_om_num >= 712)) {
	  DT_LOG_WARNING(get_logging_priority(), "om_num out of range (" << an_om_num << ")");
	  continue;
	}

	_calo_threshold_[an_om_num] = a_threshold * 1E-3 * CLHEP::volt;

	nb_entries++;

      } // while getline

      return nb_entries;
    }

    // Processing :
    dpp::base_module::process_status udd2pcd_module::process(datatools::things& event) {

      DT_THROW_IF(!is_initialized(), std::logic_error,
                  "Module '" << get_name() << "' is not initialized !");

      // Check Input unified digitized data exists, or fail
      if (!event.has(_udd_input_tag_)) {
        throw std::logic_error("Missing unified digitized data to be processed !");
        return dpp::base_module::PROCESS_ERROR;
      }

      auto & eh_data = event.get<snemo::datamodel::event_header>(snedm::labels::event_header());
      _current_event_id_ = eh_data.get_id();

      const datatools::properties & eh_properties = eh_data.get_properties();
      const double first_hit_time = eh_properties.fetch_real("first_hit_time");

      // "time_width" providing by event builed is wrong -> we will recompute it
      _first_hit_time_in_event_ = std::numeric_limits<double>::max();
      _last_hit_time_in_event_ = std::numeric_limits<double>::min();

      // Stop processing if (an existing) end time is reached
      if ((_udd2pcd_end_time_ != 0) && (first_hit_time > _udd2pcd_end_time_)) {

	if (!_udd2pcd_end_time_reached_) {
	  DT_LOG_WARNING(get_logging_priority(), "end time reached @" << _current_event_id_);
	  _udd2pcd_end_time_reached_ = true;
	}

	return dpp::base_module::PROCESS_STOP;
      }

      _udd_tree_data_.nb_events++;

      // store first/last event time
      if (_udd_tree_data_.first_event_time == 0) {
	_udd_tree_data_.run_start = (eh_data.get_timestamp().to_real() - first_hit_time) / CLHEP::second;
	_udd_tree_data_.first_event_time = first_hit_time;
      }

      _udd_tree_data_.last_event_time = first_hit_time;

      // retrieve trigger decisions
      datatools::properties::data::vint trigger_decisions;
      eh_properties.fetch("trigger_decision", trigger_decisions);

      _udd_tree_data_.nb_triggers += trigger_decisions.size();

      for (const int32_t & trigger_decision : trigger_decisions) {
	if (trigger_decision == 3) _udd_tree_data_.nb_caraco++;
	else if (trigger_decision == 5) _udd_tree_data_.nb_ape++;
	else if (trigger_decision == 6) _udd_tree_data_.nb_dave++;
      }

      //

      DT_LOG_DEBUG(get_logging_priority(), "Processing UDD2pCD on event #" << _current_event_id_);

      auto & udd_data = event.grab<snemo::datamodel::unified_digitized_data>(_udd_input_tag_);

      // Check if some 'pcd_data' are available in the data model:
      // Precalibrated Data is a single object with each hit collection
      // may, or may not, have it depending on if we run before or after
      // other calibrators
      auto & pcd_data = snedm::getOrAddToEvent<snemo::datamodel::precalibrated_data>(_pcd_output_tag_, event);

      // Always rewrite calorimeter hits
      pcd_data.calorimeter_hits().clear();

      // Always rewrite tracker hits
      pcd_data.tracker_hits().clear();

      // Check if some 'cpcd_data' are available in the data model:
      auto & cpcd_data = snedm::getOrAddToEvent<snemo::datamodel::clusterized_precalibrated_data>(_cpcd_output_tag_, event);

      // Always rewrite clusterize data
      cpcd_data.clear();

      // Main calorimeter processing method
      process_calo_impl(udd_data, pcd_data);

      // Main tracker processing method
      process_tracker_impl(udd_data, pcd_data, cpcd_data);

      // Compute/store event time width
      const double event_time_width = _last_hit_time_in_event_ - _first_hit_time_in_event_;
      auto & mutable_eh_data = event.grab<snemo::datamodel::event_header>(snedm::labels::event_header());
      datatools::properties & mutable_eh_properties = mutable_eh_data.get_properties();
      mutable_eh_properties.update("first_hit_time", _first_hit_time_in_event_);
      mutable_eh_properties.update("time_width", event_time_width);
      _time_width_histo_->Fill(event_time_width/CLHEP::millisecond);

      if (event_time_width > 20*CLHEP::millisecond)
	DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " event time width = " << event_time_width/CLHEP::millisecond << " ms");

      // Discard calorimeter UDD's waveform (if requested)
      if (_calo_discard_waveform_) {
	for (auto & udd_calo_hit : udd_data.grab_calorimeter_hits())
	  udd_calo_hit->reset_waveform();
      }

      if (datatools::logger::is_debug(get_logging_priority())) {
        DT_LOG_DEBUG(get_logging_priority(), "'" << _pcd_output_tag_ << "' bank filled with " << pcd_data.tracker_hits().size()
                     << " tracker hits and " << pcd_data.calorimeter_hits().size() << " calorimeter hits");
        {
          boost::property_tree::ptree opts;
          opts.put("indent", "[debug] ");
          pcd_data.print_tree(std::cerr, opts);
        }
      }

      return dpp::base_module::PROCESS_SUCCESS;
    }


    void udd2pcd_module::calorimeter_waveform_flagging(const snemo::datamodel::calorimeter_digitized_hit & udd_calo_hit_,
						       snemo::datamodel::precalibrated_calorimeter_hit & pcd_calo_hit_) {

      // overshoot/undershoot = waveform saturation at 4095/0
      bool overshoot_flag  = false;
      bool undershoot_flag = false;

      // rebound = sample getting above 1V
      const int16_t rebound_threshold = 3686;
      bool rebound_flag = false;

      // pileup
      const int32_t pileup_derivative_threshold = -500;
      bool pileup_flag = false;

      // variable for pileup detection
      bool derivative_rising = false;
      bool derivative_crossed_zero = false;
      // int32_t derivative_min_sample = 0;
      // int32_t derivative_zero_sample = 0;
      // int32_t derivative_min = 0;
      // int32_t derivative_max = 0;
      int32_t derivative_peak_count = 0;

      const std::vector<int16_t> & udd_calo_waveform = udd_calo_hit_.get_waveform();
      const int16_t nsamples = udd_calo_waveform.size();

      int32_t derivative_waveform[1024];
      memset(derivative_waveform, 0, sizeof(derivative_waveform));

      for (int16_t sample=0; sample<nsamples; sample++) {

	const int16_t & waveform_sample = udd_calo_waveform[sample];

	if (waveform_sample == 4095) {
	  overshoot_flag = true;
	  rebound_flag = true;

	} else if (waveform_sample > rebound_threshold) {
	  rebound_flag = true;

	} else if (waveform_sample == 0) {
	  undershoot_flag = true;

	}

        // compute the average derivative between samples [sample-16;sample-1] and [sample;sample+15]
	// to covering a full 16 samples block and cancel the known SAMLONG cyclic noise

	if ((sample < 16) || (sample >= (nsamples-16)))
	  continue; // skip sample [0, 15] and [1008,1023]

	for (int sub_sample=1; sub_sample<=16; sub_sample++)
	  derivative_waveform[sample] += udd_calo_waveform[sample+sub_sample-1] - udd_calo_waveform[sample-sub_sample];

	// we are looking for peaks on the waveform, which translate into peak on the derivative
	// - front edge the negative pulse => negative peak on derivative
	// - maximum of the peak of pulse  => derivative crossing 0
	// - falling edge of the pulse     => positive peak on the derivative

	if (derivative_waveform[sample] > derivative_waveform[sample-1]) {

	  if (!derivative_rising && (derivative_waveform[sample-1] < pileup_derivative_threshold)) {
	    // beginning of a bipolar peak candidate ...
	    derivative_rising = true;
	    // derivative_min_sample = sample-1;
	    // derivative_min = derivative_waveform[sample-1];
	    derivative_crossed_zero = false;
	  }

	  if ((derivative_waveform[sample-1] < 0) && (derivative_waveform[sample] >= 0))
	    derivative_crossed_zero = true;

	} else { // derivative is falling or flat (end of bipolar candidate)

	  if (derivative_rising && derivative_crossed_zero)
	    derivative_peak_count++;

	  derivative_rising = false;

	}

      } // for (sample)

      if (derivative_peak_count > 1)
	pileup_flag = true;

      datatools::properties & pcd_calo_hit_properties = pcd_calo_hit_.grab_auxiliaries();

      if (overshoot_flag)
	pcd_calo_hit_properties.store_flag("waveform.overshoot");

      else if (rebound_flag) {
	pcd_calo_hit_properties.store_flag("waveform.rebound");

	// DT_LOG_WARNING(get_logging_priority(), "[" << _current_event_id_ << "] "
	// 	       << snemo::datamodel::om_label(pcd_calo_hit_.get_geom_id())
	// 	       << " (" << snemo::datamodel::om_num(pcd_calo_hit_.get_geom_id())
	// 	       << ") with REBOUND waveform");
      }

      else if (pileup_flag) {
	pcd_calo_hit_properties.store_flag("waveform.pileup");

	pileup_flag = false;

	// DT_LOG_WARNING(get_logging_priority(), "[" << _current_event_id_ << "] "
	// 	       << snemo::datamodel::om_label(pcd_calo_hit_.get_geom_id())
	// 	       << " (" << snemo::datamodel::om_num(pcd_calo_hit_.get_geom_id())
	// 	       << ") with PILEUP waveform");
      }

      if (undershoot_flag)
	pcd_calo_hit_properties.store_flag("waveform.undershoot");

      else if (pileup_flag) {
	pcd_calo_hit_properties.store_flag("waveform.pileup");

	// DT_LOG_WARNING(get_logging_priority(), "[" << _current_event_id_ << "] "
	// 	       << snemo::datamodel::om_label(pcd_calo_hit_.get_geom_id())
	// 	       << " (" << snemo::datamodel::om_num(pcd_calo_hit_.get_geom_id())
	// 	       << ") with PILEUP waveform");
      }

      // if (overshoot_flag)
      //   DT_LOG_WARNING(get_logging_priority(), "[" << _current_event_id_ << "] "
      // 		 << snemo::datamodel::om_label(new_pcd_calo->get_geom_id())
      // 		 << " with OVERSHOOT waveform");

    }

    // Check if digitized calorimeter hit has signal (HT flag, LT flag, or low amplitude signal)
    bool udd2pcd_module::calo_hit_has_signal(const snemo::datamodel::calorimeter_digitized_hit & udd_calo_hit_) {

      if (udd_calo_hit_.is_high_threshold())
	return true;

      if (udd_calo_hit_.is_low_threshold_only())
	return true;

      // Check if signal < -10 mV. It (rarely) happens to get signal without HT or LT flag
      // Usually such calorimeter hit was not part of the trigger decision (random coinc.)
      // and it won't be usefull for physics, but let's tag it in the event just in case..
      if (((udd_calo_hit_.get_fwmeas_peak_amplitude()/8.0) * _calo_adc2volt_) < (-10 * 1E-3 *CLHEP::volt))
	return true;

      return false;
    }

    /// Precalibrate calorimeter pedestal
    void udd2pcd_module::precalibrate_calo_pedestal(const snemo::datamodel::calorimeter_digitized_hit & udd_calo_hit_) {

      const int om_num = snemo::datamodel::om_num(udd_calo_hit_.get_geom_id());

      const uint16_t first_read_cell = udd_calo_hit_.get_fcr();

      const std::vector<int16_t> & udd_calo_waveform = udd_calo_hit_.get_waveform();
      const int16_t nsamples =udd_calo_waveform.size();

      // make sample stop multiple of 16
      const int sample_stop = std::floor(_calo_charge_sample_max_/16.) * 16;

      for (int16_t sample=0; sample<sample_stop; sample++) {

	uint16_t cell_number = first_read_cell + sample;
	if (cell_number >= nsamples) cell_number -= nsamples;

	_calo_pedestal_sum_[om_num][cell_number] += udd_calo_waveform[sample];
	_calo_pedestal_stats_[om_num][cell_number]++;

      }

    }

    /// Precalibrate calorimeter pedestal (using first samples)
    void udd2pcd_module::precalibrate_calo_pedestal_with_first_samples(const snemo::datamodel::calorimeter_digitized_hit & udd_calo_hit_) {

      const int om_num = snemo::datamodel::om_num(udd_calo_hit_.get_geom_id());

      const uint16_t first_read_cell = udd_calo_hit_.get_fcr();

      const std::vector<int16_t> & udd_calo_waveform = udd_calo_hit_.get_waveform();
      const int16_t nsamples =udd_calo_waveform.size();

      for (int16_t sample=0; sample<_calo_baseline_nsamples_; sample++) {

	uint16_t cell_number = first_read_cell + sample;
	if (cell_number >= nsamples) cell_number -= nsamples;

	_calo_pedestal_sum_[om_num][cell_number] += udd_calo_waveform[sample];
	_calo_pedestal_stats_[om_num][cell_number]++;

      }

    }


    // Precalibrate calorimeter hits from UDD informations:
    void udd2pcd_module::precalibrate_calo_hits_fwmeas(snemo::datamodel::unified_digitized_data & udd_data_,
                                                       snemo::datamodel::PreCalibratedCalorimeterHitHdlCollection & pcd_calo_hits_) {

      // Constants
      static const double CALORIMETER_TDC_TICK = 6.25 * CLHEP::nanosecond;

      // Retrieve UDD calorimeter digitized hits
      auto& udd_calo_hits = udd_data_.grab_calorimeter_hits();

      // Loop over UDD calorimeter digitized hits
      for (auto& a_udd_calo_hit : udd_calo_hits) {

	const bool empty_waveform = not this->calo_hit_has_signal(a_udd_calo_hit.get());

	if (empty_waveform) {

	  // Use this hit for pedestal computation
	  this->precalibrate_calo_pedestal(a_udd_calo_hit.get());

	  // Discard empty waveforms if option is enabled
	  if (_calo_discard_empty_waveform_)
	    continue;

	} else {

	  // // Use this hit for pedestal computation using first samples
	  // this->precalibrate_calo_pedestal_with_first_samples(a_udd_calo_hit.get());
	}

        DT_LOG_TRACE(get_logging_priority(), "Precalibrating calo hit from " << snemo::datamodel::om_label(a_udd_calo_hit->get_geom_id()));

        // Produce a new precalibrated calorimeter hit
        auto new_pcd_calo = datatools::make_handle<snemo::datamodel::precalibrated_calorimeter_hit>();

        // Keep same hit number for calorimeter's digitized hit and precalibrated hit
        new_pcd_calo->set_hit_id(pcd_calo_hits_.size());
        new_pcd_calo->set_geom_id(a_udd_calo_hit->get_geom_id());

	// switch from digital to logical geomid
	// (use scintillator block geom IDs in place of OM geom IDs):
	if (new_pcd_calo->get_geom_id().get_type() == 1301) {
	  new_pcd_calo->grab_geom_id().set_type(1302);
	  new_pcd_calo->grab_geom_id().set_any(4);
	} else if (new_pcd_calo->get_geom_id().get_type() == 1231) {
	  new_pcd_calo->grab_geom_id().set_type(1232);
	} else if (new_pcd_calo->get_geom_id().get_type() == 1251) {
	  new_pcd_calo->grab_geom_id().set_type(1252);
	}

	const int om_num = snemo::datamodel::om_num(new_pcd_calo->get_geom_id());

        // Retrieve fwmeas digital data from UDD calorimeter hit
        const int16_t & fwmeas_baseline_d  = a_udd_calo_hit->get_fwmeas_baseline();
        const int16_t & fwmeas_amplitude_d = a_udd_calo_hit->get_fwmeas_peak_amplitude();
        const int32_t & fwmeas_charge_d    = a_udd_calo_hit->get_fwmeas_charge();
        const int32_t & fwmeas_falling_time_cfd_d = a_udd_calo_hit->get_fwmeas_falling_cell();
        const int32_t & fwmeas_rising_time_cfd_d = a_udd_calo_hit->get_fwmeas_rising_cell();

        // Convert/calibrate digital data
        const double fwmeas_baseline  = (fwmeas_baseline_d/16.0) * _calo_adc2volt_;
        const double fwmeas_amplitude = (fwmeas_amplitude_d/8.0) * _calo_adc2volt_;
        const double fwmeas_charge    = fwmeas_charge_d * _calo_adc2volt_ * _calo_sampling_period_;
        const double fwmeas_time_cfd  = (fwmeas_falling_time_cfd_d/256.0) * _calo_sampling_period_;
        const double time_tdc = a_udd_calo_hit->get_timestamp() * CALORIMETER_TDC_TICK;
        const double fwmeas_time = time_tdc - _calo_postrigger_time_ + fwmeas_time_cfd;

        // Store pre-calibrated data into pCD hit
        new_pcd_calo->set_baseline(fwmeas_baseline);
        new_pcd_calo->set_amplitude(fwmeas_amplitude);
        new_pcd_calo->set_charge(fwmeas_charge);
        new_pcd_calo->set_time(fwmeas_time);

	// Apply amplitude threshold
	if (_calo_apply_threshold_ && (fwmeas_amplitude > _calo_threshold_[om_num]))
	  continue;

        // Additional information into pCD calo datatools::properties
        datatools::properties& pcd_calo_hit_properties = new_pcd_calo->grab_auxiliaries();

        // -> store the time cfd in record window
        pcd_calo_hit_properties.store("time_cfd_ns", fwmeas_time_cfd/CLHEP::ns);

        // -> compute and store the pulse width
        const double fwmeas_rising_time_cfd = (fwmeas_rising_time_cfd_d/256.0) * _calo_sampling_period_;
        const double fwmes_width = fwmeas_rising_time_cfd - fwmeas_time_cfd;
        pcd_calo_hit_properties.store("pulse_width_ns", fwmes_width/CLHEP::ns);

	// -> store UDD's parent hit index
        pcd_calo_hit_properties.store(_udd_parent_tag_, a_udd_calo_hit->get_hit_id());

	// -> store pCD's children hit index
        datatools::properties& udd_calo_hit_properties = a_udd_calo_hit->grab_auxiliaries();
        udd_calo_hit_properties.store(_pcd_children_tag_, new_pcd_calo->get_hit_id());

	// waveform flagging
	if (a_udd_calo_hit->has_waveform())
	  calorimeter_waveform_flagging(*a_udd_calo_hit, *new_pcd_calo);

        // Append the new pCD calorimeter hit
        pcd_calo_hits_.push_back(new_pcd_calo);

	// Fill ROOT histograms
	_calo_baseline_mean_->Fill(om_num, fwmeas_baseline/(1E-3 *CLHEP::volt));
	// _calo_baseline_rms_->Fill(); // not possible/available for fwmeas
	_calo_amplitude_spectrum_->Fill(om_num, -fwmeas_amplitude/(1E-3 *CLHEP::volt));
	_calo_charge_spectrum_->Fill(om_num, -fwmeas_charge/(1E-9*CLHEP::volt*CLHEP::second));

        if (datatools::logger::is_trace(get_logging_priority()))
          new_pcd_calo->tree_dump(std::clog);
        // new_pcd_calo->print_tree(std::clog);
      }

      // std::sort(pcd_calo_hits_.begin(), pcd_calo_hits_.end(),
      // 		[](const auto & hit1, const auto & hit2){return (snemo::datamodel::gg_num(hit1->get_geom_id()) < snemo::datamodel::gg_num(hit2->get_geom_id()));});
    }

    // Precalibrate calorimeter hits from UDD informations:
    void udd2pcd_module::precalibrate_calo_hits_swmeas(snemo::datamodel::unified_digitized_data & udd_data_,
                                                       snemo::datamodel::PreCalibratedCalorimeterHitHdlCollection & pcd_calo_hits_) {

      // Constants
      static const double CALORIMETER_TDC_TICK = 6.25 * CLHEP::nanosecond;

      // Retrieve UDD calorimeter digitized hits
      auto& udd_calo_hits = udd_data_.grab_calorimeter_hits();

      // Loop over UDD calorimeter digitized hits
      for (auto& a_udd_calo_hit : udd_calo_hits) {

	const bool empty_waveform = not this->calo_hit_has_signal(a_udd_calo_hit.get());

	if (empty_waveform) {

	  // Use this hit for pedestal computation
	  this->precalibrate_calo_pedestal(a_udd_calo_hit.get());

	  // Discard empty waveforms if option is enabled
	  if (_calo_discard_empty_waveform_)
	    continue;
	}

        DT_LOG_TRACE(get_logging_priority(), "Precalibrating calo hit from " << snemo::datamodel::om_label(a_udd_calo_hit->get_geom_id()));

	const int om_num = snemo::datamodel::om_num(a_udd_calo_hit->get_geom_id());

        // Produce a new precalibrated calorimeter hit
        auto new_pcd_calo = datatools::make_handle<snemo::datamodel::precalibrated_calorimeter_hit>();

        // Keep same hit number for calorimeter's digitized hit and precalibrated hit
        new_pcd_calo->set_hit_id(pcd_calo_hits_.size());
        new_pcd_calo->set_geom_id(a_udd_calo_hit->get_geom_id());

	// switch from digital to logical geomid
	// (use scintillator block geom IDs in place of OM geom IDs):
	if (new_pcd_calo->get_geom_id().get_type() == 1301) {
	  new_pcd_calo->grab_geom_id().set_type(1302);
	  new_pcd_calo->grab_geom_id().set_any(4);
	} else if (new_pcd_calo->get_geom_id().get_type() == 1231) {
	  new_pcd_calo->grab_geom_id().set_type(1232);
	} else if (new_pcd_calo->get_geom_id().get_type() == 1251) {
	  new_pcd_calo->grab_geom_id().set_type(1252);
	}

        const std::vector<int16_t> & a_udd_calo_waveform = a_udd_calo_hit->get_waveform();

	// Baseline
	double swmeas_baseline_sum  = 0.0;
	double swmeas_baseline_sum2 = 0.0;
	double swmeas_baseline_min = INT16_MAX;

	for (int sample=0; sample<_calo_baseline_nsamples_; sample++) {
	  const int16_t & waveform_sample = a_udd_calo_waveform[sample];
	  swmeas_baseline_sum += waveform_sample;
	  swmeas_baseline_sum2 += waveform_sample*waveform_sample;

	  if (waveform_sample < swmeas_baseline_min)
	    swmeas_baseline_min = waveform_sample;
	}

        const double swmeas_baseline_adc_mean = swmeas_baseline_sum/_calo_baseline_nsamples_;
        const double swmeas_baseline_adc_sigma2 = swmeas_baseline_sum2/_calo_baseline_nsamples_ - swmeas_baseline_adc_mean*swmeas_baseline_adc_mean;
        const double swmeas_baseline_value = (swmeas_baseline_adc_mean - 2048) * _calo_adc2volt_;
        const double swmeas_baseline_error = sqrt(swmeas_baseline_adc_sigma2) * _calo_adc2volt_; // RMS-like error
        new_pcd_calo->set_baseline(swmeas_baseline_value);
        new_pcd_calo->set_sigma_baseline(swmeas_baseline_error);

	// compute minimal amplitude within baseline range
	swmeas_baseline_min -= swmeas_baseline_adc_mean;
	swmeas_baseline_min *= _calo_adc2volt_;

	// Check for pre-peak using RMS threshold
	if (swmeas_baseline_error > _calo_baseline_rms_max_) {

	  // DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " pre-peak detected for " << new_pcd_calo->get_geom_id());

	} else {

	  // No pre-peak => use also this hit for pedestal computation (using first samples)
	  if (!empty_waveform) // at this stage empty waveform were already used for that!
	    this->precalibrate_calo_pedestal_with_first_samples(a_udd_calo_hit.get());
	}

	// Amplitude
        int16_t min_amplitude_adc = INT16_MAX;
        int16_t min_amplitude_sample = 0;

        const int16_t nsamples = a_udd_calo_waveform.size();

	for (int16_t sample=0; sample<_calo_charge_sample_max_; sample++) {
	  const int16_t & waveform_sample = a_udd_calo_waveform[sample];
	  if (waveform_sample < min_amplitude_adc) {
	    min_amplitude_adc = waveform_sample;
	    min_amplitude_sample = sample;
	  }
	}

	const double swmeas_amplitude_adc = min_amplitude_adc - swmeas_baseline_adc_mean;
	const double swmeas_amplitude_adc_sigma2 = 0.5*0.5 + swmeas_baseline_adc_sigma2;
	const double swmeas_amplitude = swmeas_amplitude_adc * _calo_adc2volt_;
	const double swmeas_amplitude_error = sqrt(swmeas_amplitude_adc_sigma2) * _calo_adc2volt_;
        new_pcd_calo->set_amplitude(swmeas_amplitude);
	new_pcd_calo->set_sigma_amplitude(swmeas_amplitude_error);

	// Apply amplitude threshold
	if (_calo_apply_threshold_ && (swmeas_amplitude > _calo_threshold_[om_num]))
	  continue;

        // Time CFD
        const double cfd_threshold_adc = swmeas_baseline_adc_mean + _calo_time_cfd_ratio_*swmeas_amplitude_adc;

        // Look for waveform sample crossing threshold (front side of the pulse)
        int16_t sample_i = 0;
        for (sample_i=min_amplitude_sample ; sample_i>0; sample_i--) {
          const int16_t & waveform_sample = a_udd_calo_waveform[sample_i];
          if (waveform_sample >= cfd_threshold_adc)
            break;
        }

        // Interpolate with pol1 the two consecutives samples to retrieve the falling time
        double swmeas_falling_time_cfd_sample = 0;
        if (sample_i != (nsamples-2)) {
          const double sample_x1 = sample_i;
          const double sample_x2 = sample_i+1;
          const double sample_y1 = a_udd_calo_waveform[sample_x1];
          const double sample_y2 = a_udd_calo_waveform[sample_x2];
          const double pol1_a = (sample_y2-sample_y1)/(sample_x2-sample_x1);
          const double pol1_b = sample_y1-pol1_a*sample_x1;
	  swmeas_falling_time_cfd_sample = (pol1_a != 0) ? (cfd_threshold_adc-pol1_b)/pol1_a : (sample_x1+sample_x2)/2;
        }

        const double time_tdc = a_udd_calo_hit->get_timestamp() * CALORIMETER_TDC_TICK;
        const double swmeas_falling_time_cfd = swmeas_falling_time_cfd_sample * _calo_sampling_period_;
        const double swmeas_falling_time = time_tdc - _calo_postrigger_time_ + swmeas_falling_time_cfd;
        new_pcd_calo->set_time(swmeas_falling_time);

        // Look for waveform sample crossing threshold (back side of the pulse)
        for (sample_i=min_amplitude_sample ; sample_i<nsamples; sample_i++) {
          const int16_t & waveform_sample = a_udd_calo_waveform[sample_i];
          if (waveform_sample >= cfd_threshold_adc)
            break;
        }

        // Interpolate with pol1 the two consecutives samples to retrieve the rising time
        double swmeas_rising_time_cfd_sample = 0;
        if (sample_i < (nsamples-2)) {
          const double sample_x1 = sample_i-1;
          const double sample_x2 = sample_i;
          const double sample_y1 = a_udd_calo_waveform[sample_x1];
          const double sample_y2 = a_udd_calo_waveform[sample_x2];
          const double pol1_a = (sample_y2-sample_y1)/(sample_x2-sample_x1);
          const double pol1_b = sample_y1-pol1_a*sample_x1;
          swmeas_rising_time_cfd_sample = (cfd_threshold_adc-pol1_b)/pol1_a;
        }

        // Charge
        int16_t charge_sample_start = 0, charge_sample_stop = 0;
	// - select either peak time or cfd time
	if (_calo_charge_nsamples_before_cfd_ != 0) {
	  charge_sample_start = std::round(swmeas_falling_time_cfd_sample);
	  charge_sample_start -= _calo_charge_nsamples_before_cfd_;
	} else {
	  charge_sample_start = min_amplitude_sample;
	  charge_sample_start -= _calo_charge_nsamples_before_peak_;
	}
	// // - check for negative value
	// if (charge_sample_start < 0) {
	//   DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " charge sample start = "
	// 		 << charge_sample_start << " for " << new_pcd_calo->get_geom_id()
	// 		 << "(" << om_num << ")");
	//   charge_sample_start = 0;
	// }
	// - prepare and check sample stop
        charge_sample_stop = charge_sample_start + _calo_charge_nsamples_;
        if (charge_sample_stop > nsamples) charge_sample_stop = nsamples;
	charge_sample_stop = std::min(charge_sample_stop, _calo_charge_sample_max_);
	// - make the charge integration window multiple of 16
	charge_sample_stop = charge_sample_start + 16 * ((charge_sample_stop - charge_sample_start) / 16);
	// - charge integration
        double swmeas_charge_sum = 0;
        for (int16_t sample=charge_sample_start; sample<charge_sample_stop; sample++) {
          const int16_t & waveform_sample = a_udd_calo_waveform[sample];
          swmeas_charge_sum += waveform_sample;
        }
	// - baseline subtraction
        swmeas_charge_sum -= (charge_sample_stop-charge_sample_start)*swmeas_baseline_adc_mean;
	// - store result
        const double swmeas_charge = swmeas_charge_sum * _calo_adc2volt_ * _calo_sampling_period_;
        const double swmeas_charge_sigma2 = (0.5*0.5 + swmeas_baseline_adc_sigma2)*(charge_sample_stop-charge_sample_start);
        const double swmeas_charge_error = sqrt(swmeas_charge_sigma2) * _calo_adc2volt_ * _calo_sampling_period_;
        new_pcd_calo->set_charge(swmeas_charge);
        new_pcd_calo->set_sigma_charge(swmeas_charge_error);

        // Additional information into pCD calo properties
        datatools::properties& pcd_calo_hit_properties = new_pcd_calo->grab_auxiliaries();

        // -> store the time cfd in record window
        pcd_calo_hit_properties.store("time_cfd_ns", swmeas_falling_time_cfd/CLHEP::ns);

        // -> compute and store the pulse width
        const double swmeas_rising_time_cfd = swmeas_rising_time_cfd_sample * _calo_sampling_period_;
        const double swmes_pulse_width = swmeas_rising_time_cfd - swmeas_falling_time_cfd;
        pcd_calo_hit_properties.store("pulse_width_ns", swmes_pulse_width/CLHEP::ns);

	// -> store UDD's parent hit index
        pcd_calo_hit_properties.store(_udd_parent_tag_, a_udd_calo_hit->get_hit_id());

	// -> store pCD's children hit index
        datatools::properties& udd_calo_hit_properties = a_udd_calo_hit->grab_auxiliaries();
        udd_calo_hit_properties.store(_pcd_children_tag_, new_pcd_calo->get_hit_id());

	// waveform flagging
	calorimeter_waveform_flagging(*a_udd_calo_hit, *new_pcd_calo);

	// additional waveform flagging (peak in baseline)
	if (swmeas_baseline_min < (-5 * 1E-3 *CLHEP::volt))
	  pcd_calo_hit_properties.store_flag("waveform.baseline_peak");

        // Append the new pCD calorimeter hit
        pcd_calo_hits_.push_back(new_pcd_calo);

	// Save waveform
	if (_calo_save_waveform_) {

	  gStyle->SetOptStat(0);
	  gStyle->SetOptTitle(1);

	  TH1F pcd_waveform ("pcd_waveform", ";Time (ns);Amplitude (mV)", 1024, 0, 400);
	  TH1F pedestal_waveform ("pedestal_waveform", ";Time (ns);Amplitude (mV)", 1024, 0, 400);

	  const std::string om_label = snemo::datamodel::om_label(a_udd_calo_hit->get_geom_id());
	  std::string histo_title = Form("Run %d // Event %d // OM %d (%s)",
					 _current_event_id_.get_run_number(),
					 _current_event_id_.get_event_number(),
					 om_num, om_label.c_str());
	  pcd_waveform.SetTitle(histo_title.c_str());

	  for (int sample=0; sample<nsamples; sample++) {
	    double sample_amplitude = (a_udd_calo_waveform[sample] - 2048) * _calo_adc2volt_;
	    // sample_amplitude -= swmeas_baseline_value;
	    pcd_waveform.SetBinContent(1+sample, sample_amplitude / (1E-3 * CLHEP::volt));
	  }

	  // preparation of pedestal waveform if calo pedestal database
	  // was given (but without "subtract_pedestal" option enabled)

	  if (_calo_pedestal_.size() > 0) {

	    const uint16_t first_read_cell = a_udd_calo_hit->get_fcr();

	    for (int sample=0; sample<nsamples; sample++) {
	      uint16_t cell_number = first_read_cell + sample;
	      if (cell_number >= nsamples) cell_number -= nsamples;
	      double sample_amplitude = (_calo_pedestal_[om_num][cell_number] - 2048) * _calo_adc2volt_;
	      pedestal_waveform.SetBinContent(1+sample, sample_amplitude / (1E-3 * CLHEP::volt));
	    }
	  }

	  TCanvas waveform_canvas ("waveform_canvas", "");
	  pcd_waveform.Draw();

	  pedestal_waveform.SetLineColor(kGreen+2);
	  pedestal_waveform.Draw("same");

	  pcd_waveform.Draw("same");

	  const double charge_line_min = (swmeas_baseline_value - 0.05*swmeas_amplitude) / (1E-3 * CLHEP::volt);
	  const double charge_line_max = (swmeas_baseline_value + 0.05*swmeas_amplitude) / (1E-3 * CLHEP::volt);

	  TLine charge_line_start (charge_sample_start*_calo_sampling_period_, charge_line_min,
				   charge_sample_start*_calo_sampling_period_, charge_line_max);
	  charge_line_start.SetLineColor(kRed);
	  charge_line_start.SetLineWidth(2);
	  charge_line_start.Draw();

	  TLine charge_line_stop (charge_sample_stop*_calo_sampling_period_, charge_line_min,
				   charge_sample_stop*_calo_sampling_period_, charge_line_max);
	  charge_line_stop.SetLineColor(kRed);
	  charge_line_stop.SetLineWidth(2);
	  charge_line_stop.Draw();

	  std::string waveform_filename;
	  waveform_filename = _calo_save_waveform_path_;
	  waveform_filename += _current_event_id_.to_string().c_str();
	  waveform_filename += Form("_%03d.%s", om_num, _calo_save_waveform_format_.c_str());
	  waveform_canvas.SaveAs(waveform_filename.c_str());
	}

	// Fill ROOT histograms
	if ((om_num == 273) || (om_num == 274)) // special channel with SAMLONG hardware offset
	  _calo_baseline_mean_->Fill(om_num, 100 + swmeas_baseline_value/(1E-3 *CLHEP::volt));
	else
	  _calo_baseline_mean_->Fill(om_num, swmeas_baseline_value/(1E-3 *CLHEP::volt));
	_calo_baseline_rms_->Fill(om_num, swmeas_baseline_error/(1E-3 *CLHEP::volt));
	_calo_amplitude_spectrum_->Fill(om_num, -swmeas_amplitude/(1E-3 *CLHEP::volt));
	_calo_charge_spectrum_->Fill(om_num, -swmeas_charge/(1E-9*CLHEP::volt*CLHEP::second));

        if (datatools::logger::is_trace(get_logging_priority()))
          new_pcd_calo->tree_dump(std::clog);
      }

      // std::sort(pcd_calo_hits_.begin(), pcd_calo_hits_.end(),
      // 		[](const auto & hit1, const auto & hit2){return (snemo::datamodel::gg_num(hit1->get_geom_id()) < snemo::datamodel::gg_num(hit2->get_geom_id()));});
    }

    // Precalibrate calorimeter hits from UDD informations using pedestal subraction
    void udd2pcd_module::precalibrate_calo_hits_swmeas2(snemo::datamodel::unified_digitized_data & udd_data_,
							snemo::datamodel::PreCalibratedCalorimeterHitHdlCollection & pcd_calo_hits_) {

      // Constants
      static const double CALORIMETER_TDC_TICK = 6.25 * CLHEP::nanosecond;

      // Retrieve UDD calorimeter digitized hits
      auto& udd_calo_hits = udd_data_.grab_calorimeter_hits();

      // Loop over UDD calorimeter digitized hits
      for (auto& a_udd_calo_hit : udd_calo_hits) {

	const bool empty_waveform = not this->calo_hit_has_signal(a_udd_calo_hit.get());

	if (empty_waveform) {

	  // Use this hit for pedestal computation
	  this->precalibrate_calo_pedestal(a_udd_calo_hit.get());

	  // Discard empty waveforms if option is enabled
	  if (_calo_discard_empty_waveform_)
	    continue;
	}

        DT_LOG_TRACE(get_logging_priority(), "Precalibrating calo hit from " << snemo::datamodel::om_label(a_udd_calo_hit->get_geom_id()));

	const int om_num = snemo::datamodel::om_num(a_udd_calo_hit->get_geom_id());

        // Produce a new precalibrated calorimeter hit
        auto new_pcd_calo = datatools::make_handle<snemo::datamodel::precalibrated_calorimeter_hit>();

        // Keep same hit number for calorimeter's digitized hit and precalibrated hit
        new_pcd_calo->set_hit_id(pcd_calo_hits_.size());
        new_pcd_calo->set_geom_id(a_udd_calo_hit->get_geom_id());

	// switch from digital to logical geomid
	// (use scintillator block geom IDs in place of OM geom IDs):
	if (new_pcd_calo->get_geom_id().get_type() == 1301) {
	  new_pcd_calo->grab_geom_id().set_type(1302);
	  new_pcd_calo->grab_geom_id().set_any(4);
	} else if (new_pcd_calo->get_geom_id().get_type() == 1231) {
	  new_pcd_calo->grab_geom_id().set_type(1232);
	} else if (new_pcd_calo->get_geom_id().get_type() == 1251) {
	  new_pcd_calo->grab_geom_id().set_type(1252);
	}

        const std::vector<int16_t> & a_udd_calo_waveform = a_udd_calo_hit->get_waveform();
        const int16_t nsamples = a_udd_calo_waveform.size();

	// Waveform with pedestal subtracted (still in ADC unit)
	std::vector<double> a_pcd_calo_waveform;
	a_pcd_calo_waveform.reserve(nsamples);

	// Baseline
	double swmeas_baseline_sum  = 0.0;
	double swmeas_baseline_sum2 = 0.0;
	double swmeas_baseline_min = INT16_MAX;

	const uint16_t first_read_cell = a_udd_calo_hit->get_fcr();

	for (int16_t sample=0; sample<nsamples; sample++) {

	  uint16_t cell_number = first_read_cell + sample;
	  if (cell_number >= nsamples) cell_number -= nsamples;

	  // subtract pedestal and build precalibrated waveform
	  double waveform_sample = a_udd_calo_waveform[sample];
	  waveform_sample -= _calo_pedestal_[om_num][cell_number];
	  a_pcd_calo_waveform.push_back(waveform_sample);

	  // compute baseline sums
	  if (sample < _calo_baseline_nsamples_) {
	    swmeas_baseline_sum2 += waveform_sample*waveform_sample;
	    swmeas_baseline_sum += waveform_sample;

	    if (waveform_sample < swmeas_baseline_min)
	      swmeas_baseline_min = waveform_sample;
	  }
	}

	const double swmeas_baseline_adc_mean = swmeas_baseline_sum/_calo_baseline_nsamples_;
	const double swmeas_baseline_adc_sigma2 = swmeas_baseline_sum2/_calo_baseline_nsamples_ - swmeas_baseline_adc_mean*swmeas_baseline_adc_mean;
	const double swmeas_baseline_value = swmeas_baseline_adc_mean * _calo_adc2volt_;
	const double swmeas_baseline_error = sqrt(swmeas_baseline_adc_sigma2) * _calo_adc2volt_;
        new_pcd_calo->set_baseline(swmeas_baseline_value);
        new_pcd_calo->set_sigma_baseline(swmeas_baseline_error);

	// compute minimal amplitude within baseline range
	swmeas_baseline_min -= swmeas_baseline_adc_mean;
	swmeas_baseline_min *= _calo_adc2volt_;

	// Check for pre-peak using RMS threshold
	if (swmeas_baseline_error > _calo_baseline_rms_max_) {

	  // DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " pre-peak detected for " << new_pcd_calo->get_geom_id());

	} else {

	  // No pre-peak => use also this hit for pedestal computation (using first samples)
	  if (!empty_waveform) // at this stage empty waveform were already used for that!
	    this->precalibrate_calo_pedestal_with_first_samples(a_udd_calo_hit.get());
	}

        // Amplitude
        double min_amplitude_adc = (double)(INT16_MAX);
        int16_t min_amplitude_sample = 0;

	for (int16_t sample=0; sample<_calo_charge_sample_max_; sample++) {
	  const double waveform_sample = a_pcd_calo_waveform[sample];
	  if (waveform_sample < min_amplitude_adc) {
	    min_amplitude_adc = waveform_sample;
	    min_amplitude_sample = sample;
	  }
	}

        const double swmeas_amplitude_adc = min_amplitude_adc - swmeas_baseline_adc_mean;
        const double swmeas_amplitude_adc_sigma2 = 0.5*0.5 + swmeas_baseline_adc_sigma2;
        const double swmeas_amplitude = swmeas_amplitude_adc * _calo_adc2volt_;
	const double swmeas_amplitude_error = sqrt(swmeas_amplitude_adc_sigma2) * _calo_adc2volt_;
        new_pcd_calo->set_amplitude(swmeas_amplitude);
	new_pcd_calo->set_sigma_amplitude(swmeas_amplitude_error);

	// Apply amplitude threshold
	if (_calo_apply_threshold_ && (swmeas_amplitude > _calo_threshold_[om_num]))
	  continue;

        // Time CFD
        const double cfd_threshold_adc = swmeas_baseline_adc_mean + _calo_time_cfd_ratio_*swmeas_amplitude_adc;

        // Look for waveform sample crossing threshold (front side of the pulse)
        int16_t sample_i = 0;
        for (sample_i=min_amplitude_sample ; sample_i>0; sample_i--) {
          const double & waveform_sample = a_pcd_calo_waveform[sample_i];
          if (waveform_sample >= cfd_threshold_adc)
            break;
        }

        // Interpolate with pol1 the two consecutives samples to retrieve the falling time
        double swmeas_falling_time_cfd_sample = 0;
        if (sample_i != (nsamples-2)) {
          const double sample_x1 = sample_i;
          const double sample_x2 = sample_i+1;
          const double sample_y1 = a_pcd_calo_waveform[sample_x1];
          const double sample_y2 = a_pcd_calo_waveform[sample_x2];
          const double pol1_a = (sample_y2-sample_y1)/(sample_x2-sample_x1);
          const double pol1_b = sample_y1-pol1_a*sample_x1;
	  swmeas_falling_time_cfd_sample = (pol1_a != 0) ? (cfd_threshold_adc-pol1_b)/pol1_a : (sample_x1+sample_x2)/2;
        }

        const double time_tdc = a_udd_calo_hit->get_timestamp() * CALORIMETER_TDC_TICK;
        const double swmeas_falling_time_cfd = swmeas_falling_time_cfd_sample * _calo_sampling_period_;
        const double swmeas_falling_time = time_tdc - _calo_postrigger_time_ + swmeas_falling_time_cfd;
        new_pcd_calo->set_time(swmeas_falling_time);

        // Look for waveform sample crossing threshold (back side of the pulse)
        for (sample_i=min_amplitude_sample ; sample_i<nsamples; sample_i++) {
          const double & waveform_sample = a_pcd_calo_waveform[sample_i];
          if (waveform_sample >= cfd_threshold_adc)
            break;
        }

        // Interpolate with pol1 the two consecutives samples to retrieve the rising time
        double swmeas_rising_time_cfd_sample = 0;
        if (sample_i < (nsamples-2)) {
          const double sample_x1 = sample_i-1;
          const double sample_x2 = sample_i;
          const double sample_y1 = a_pcd_calo_waveform[sample_x1];
          const double sample_y2 = a_pcd_calo_waveform[sample_x2];
          const double pol1_a = (sample_y2-sample_y1)/(sample_x2-sample_x1);
          const double pol1_b = sample_y1-pol1_a*sample_x1;
          swmeas_rising_time_cfd_sample = (cfd_threshold_adc-pol1_b)/pol1_a;
        }

        // Charge
        int16_t charge_sample_start = 0, charge_sample_stop = 0;
	// - select either peak time or cfd time
	if (_calo_charge_nsamples_before_cfd_ != 0) {
	  charge_sample_start = std::round(swmeas_falling_time_cfd_sample);
	  charge_sample_start -= _calo_charge_nsamples_before_cfd_;
	} else {
	  charge_sample_start = min_amplitude_sample;
	  charge_sample_start -= _calo_charge_nsamples_before_peak_;
	}
	// // - check for negative value
	// if (charge_sample_start < 0) {
	//   DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " charge sample start = "
	// 		 << charge_sample_start << " for " << new_pcd_calo->get_geom_id()
	// 		 << "(" << om_num << ")");
	//   charge_sample_start = 0;
	// }
	// - prepare and check sample stop
        charge_sample_stop = charge_sample_start + _calo_charge_nsamples_;
        if (charge_sample_stop > nsamples) charge_sample_stop = nsamples;
	charge_sample_stop = std::min(charge_sample_stop, _calo_charge_sample_max_);
	// - make the charge integration window multiple of 16
	charge_sample_stop = charge_sample_start + 16 * ((charge_sample_stop - charge_sample_start) / 16);
	// - charge integration
        double swmeas_charge_sum = 0;
        for (int16_t sample=charge_sample_start; sample<charge_sample_stop; sample++) {
          const double & waveform_sample = a_pcd_calo_waveform[sample];
          swmeas_charge_sum += waveform_sample;
        }
	// - baseline subtraction
        swmeas_charge_sum -= (charge_sample_stop-charge_sample_start)*swmeas_baseline_adc_mean;
	// - store result
        const double swmeas_charge = swmeas_charge_sum * _calo_adc2volt_ * _calo_sampling_period_;
        const double swmeas_charge_sigma2 = (0.5*0.5 + swmeas_baseline_adc_sigma2)*(charge_sample_stop-charge_sample_start);
        const double swmeas_charge_error = sqrt(swmeas_charge_sigma2) * _calo_adc2volt_ * _calo_sampling_period_;
        new_pcd_calo->set_charge(swmeas_charge);
        new_pcd_calo->set_sigma_charge(swmeas_charge_error);

        // Additional information into pCD calo properties
        datatools::properties& pcd_calo_hit_properties = new_pcd_calo->grab_auxiliaries();

        // -> store the time cfd in record window
        pcd_calo_hit_properties.store("time_cfd_ns", swmeas_falling_time_cfd/CLHEP::ns);

        // -> compute and store the pulse width
        const double swmeas_rising_time_cfd = swmeas_rising_time_cfd_sample * _calo_sampling_period_;
        const double swmes_pulse_width = swmeas_rising_time_cfd - swmeas_falling_time_cfd;
        pcd_calo_hit_properties.store("pulse_width_ns", swmes_pulse_width/CLHEP::ns);

	// -> store UDD's parent hit index
        pcd_calo_hit_properties.store(_udd_parent_tag_, a_udd_calo_hit->get_hit_id());

	// -> store pCD's children hit index
        datatools::properties& udd_calo_hit_properties = a_udd_calo_hit->grab_auxiliaries();
        udd_calo_hit_properties.store(_pcd_children_tag_, new_pcd_calo->get_hit_id());

	// waveform flagging
	calorimeter_waveform_flagging(*a_udd_calo_hit, *new_pcd_calo);

	// additional waveform flagging (peak in baseline)
	if (swmeas_baseline_min < (-5 * 1E-3 *CLHEP::volt))
	  pcd_calo_hit_properties.store_flag("waveform.baseline_peak");

        // Append the new pCD calorimeter hit
        pcd_calo_hits_.push_back(new_pcd_calo);

	// Save waveform
	if (_calo_save_waveform_) {

	  gStyle->SetOptStat(0);
	  gStyle->SetOptTitle(1);

	  TH1F pcd_waveform ("pcd_waveform", ";Time (ns);Amplitude (mV)", 1024, 0, 400);

	  const std::string om_label = snemo::datamodel::om_label(a_udd_calo_hit->get_geom_id());
	  std::string histo_title = Form("Run %d // Event %d // OM %d (%s)",
					 _current_event_id_.get_run_number(),
					 _current_event_id_.get_event_number(),
					 om_num, om_label.c_str());
	  pcd_waveform.SetTitle(histo_title.c_str());

	  for (int sample=0; sample<nsamples; sample++) {
	    double sample_amplitude = a_pcd_calo_waveform[sample] * _calo_adc2volt_;
	    // sample_amplitude -= swmeas_baseline_value;
	    pcd_waveform.SetBinContent(1+sample, sample_amplitude / (1E-3 * CLHEP::volt));
	  }

	  TCanvas waveform_canvas ("waveform_canvas", "");
	  pcd_waveform.Draw();

	  const double baseline_mv = swmeas_baseline_value/(1E-3 *CLHEP::volt);

	  // TLine baseline_line (0, baseline_mv, _calo_baseline_nsamples_*_calo_sampling_period_, baseline_mv);
	  // baseline_line.SetLineColor(kCyan+1);
	  TLine baseline_line (0, baseline_mv, nsamples*_calo_sampling_period_, baseline_mv);
	  baseline_line.SetLineColor(kBlack);
	  baseline_line.SetLineWidth(2);
	  baseline_line.Draw();

	  pcd_waveform.Draw("same");

	  const double charge_line_min = (swmeas_baseline_value - 0.05*swmeas_amplitude) / (1E-3 * CLHEP::volt);
	  const double charge_line_max = (swmeas_baseline_value + 0.05*swmeas_amplitude) / (1E-3 * CLHEP::volt);

	  TLine charge_line_start (charge_sample_start*_calo_sampling_period_, charge_line_min,
				   charge_sample_start*_calo_sampling_period_, charge_line_max);
	  charge_line_start.SetLineColor(kRed);
	  charge_line_start.SetLineWidth(2);
	  charge_line_start.Draw();

	  TLine charge_line_stop (charge_sample_stop*_calo_sampling_period_, charge_line_min,
				   charge_sample_stop*_calo_sampling_period_, charge_line_max);
	  charge_line_stop.SetLineColor(kRed);
	  charge_line_stop.SetLineWidth(2);
	  charge_line_stop.Draw();

	  std::string waveform_filename;
	  waveform_filename = _calo_save_waveform_path_;
	  waveform_filename += _current_event_id_.to_string().c_str();
	  waveform_filename += Form("_%03d.%s", om_num, _calo_save_waveform_format_.c_str());
	  waveform_canvas.SaveAs(waveform_filename.c_str());
	}

	// Fill ROOT histograms
	_calo_baseline_mean_->Fill(om_num, swmeas_baseline_value/(1E-3 *CLHEP::volt));
	_calo_baseline_rms_->Fill(om_num, swmeas_baseline_error/(1E-3 *CLHEP::volt));
	_calo_amplitude_spectrum_->Fill(om_num, -swmeas_amplitude/(1E-3 *CLHEP::volt));
	_calo_charge_spectrum_->Fill(om_num, -swmeas_charge/(1E-9*CLHEP::volt*CLHEP::second));

        if (datatools::logger::is_trace(get_logging_priority()))
          new_pcd_calo->tree_dump(std::clog);
      }

      // std::sort(pcd_calo_hits_.begin(), pcd_calo_hits_.end(),
      // 		[](const auto & hit1, const auto & hit2){return (snemo::datamodel::gg_num(hit1->get_geom_id()) < snemo::datamodel::gg_num(hit2->get_geom_id()));});
    }

    void udd2pcd_module::process_calo_impl(snemo::datamodel::unified_digitized_data & udd_data_,
                                           snemo::datamodel::precalibrated_data & pcd_data_) {

      if (_calo_pcd_algo_ == ALGO_CALO_FWMEASUREMENT)
        precalibrate_calo_hits_fwmeas(udd_data_, pcd_data_.calorimeter_hits());

      else if (_calo_pcd_algo_ == ALGO_CALO_SWMEASUREMENT) {

	if (_calo_subtract_pedestal_)
	  precalibrate_calo_hits_swmeas2(udd_data_, pcd_data_.calorimeter_hits());

	else
	  precalibrate_calo_hits_swmeas(udd_data_, pcd_data_.calorimeter_hits());
      }

      // iterate over precalibrated calo hits to look for earliest/latest time

      for (const auto & pcd_calo_hit : pcd_data_.calorimeter_hits()) {
	const double & pcd_calo_time = pcd_calo_hit->get_time();
	if (pcd_calo_time < _first_hit_time_in_event_)
	  _first_hit_time_in_event_ = pcd_calo_time;
	if (pcd_calo_time > _last_hit_time_in_event_)
	  _last_hit_time_in_event_ = pcd_calo_time;
      }

    }

    // Precalibrate tracker hits from UDD informations:
    void udd2pcd_module::precalibrate_tracker_hits_earliest(snemo::datamodel::unified_digitized_data & udd_data_,
                                                            snemo::datamodel::PreCalibratedTrackerHitHdlCollection & pcd_tracker_hits_) {
      // Constants
      static const double TRACKER_TDC_TICK = 12.5 * CLHEP::nanosecond;

      // Retrieve UDD tracker digitized hits
      auto& udd_tracker_hits = udd_data_.grab_tracker_hits();

      // Loop over UDD tracker digitized hits
      for (auto& a_udd_tracker_hit : udd_tracker_hits) {

        DT_LOG_TRACE(get_logging_priority(), "Precalibrating tracker hit from " << snemo::datamodel::gg_label(a_udd_tracker_hit->get_geom_id()));

        // Loop over all gg_times and keep trace of the earliest timestamps
        int64_t first_anode_timestamp[5];
        std::fill(std::begin(first_anode_timestamp), std::end(first_anode_timestamp), std::numeric_limits<int64_t>::max());
        int64_t first_bottom_cathode_timestamp = std::numeric_limits<int64_t>::max();
        int64_t first_top_cathode_timestamp = std::numeric_limits<int64_t>::max();

	// iterate first over ANODE_R0 and find earliest hit
	for (auto& udd_tracker_times : a_udd_tracker_hit->get_times()) {
	  if (udd_tracker_times.has_anode_time(snemo::datamodel::tracker_digitized_hit::ANODE_R0)) {
	    const int64_t & anode_timestamp = udd_tracker_times.get_anode_time(snemo::datamodel::tracker_digitized_hit::ANODE_R0);
	    if (anode_timestamp != 0) // bug from RED/UDD bridge (to fix)
	      if (anode_timestamp < first_anode_timestamp[0])
		first_anode_timestamp[0] = anode_timestamp;
	  }
	}

	for (auto& udd_tracker_times : a_udd_tracker_hit->get_times()) {

	  // iterate over ANODE_Ri hits and find earliest hit AFTER first anode hit
          for (int ANODE_Ri=1; ANODE_Ri<5; ANODE_Ri++) {
            if (udd_tracker_times.has_anode_time(ANODE_Ri)) {
              const int64_t & anode_timestamp = udd_tracker_times.get_anode_time(ANODE_Ri);
	      if (anode_timestamp < first_anode_timestamp[ANODE_Ri])
		if (anode_timestamp > first_anode_timestamp[0])
		  first_anode_timestamp[ANODE_Ri] = anode_timestamp;
	    }
          }

	  // find earliest bottom cathode hit AFTER first anode hit
          if (udd_tracker_times.has_bottom_cathode_time()) {
            const int64_t & bottom_cathode_timestamp = udd_tracker_times.get_bottom_cathode_time();
            if (bottom_cathode_timestamp < first_bottom_cathode_timestamp)
	      if (bottom_cathode_timestamp > first_anode_timestamp[0])
		first_bottom_cathode_timestamp = bottom_cathode_timestamp;
          }

	  // find earliest top cathode hit AFTER first anode hit
          if (udd_tracker_times.has_top_cathode_time()) {
            const int64_t & top_cathode_timestamp = udd_tracker_times.get_top_cathode_time();
            if (top_cathode_timestamp < first_top_cathode_timestamp)
	      if (top_cathode_timestamp > first_anode_timestamp[0])
		first_top_cathode_timestamp = top_cathode_timestamp;
          }

        }

        // Skip the UDD tracker hit without anode R0 timestamp
        if (first_anode_timestamp[0] == std::numeric_limits<int64_t>::max())
          continue;

        auto new_pcd_tracker = datatools::make_handle<snemo::datamodel::precalibrated_tracker_hit>();

        // Keep same hit number for tracker's digitized hit and precalibrated hit
        new_pcd_tracker->set_hit_id(pcd_tracker_hits_.size());
        new_pcd_tracker->set_geom_id(a_udd_tracker_hit->get_geom_id());

	// Use "drift cell core" volume's type in place of "drift cell"'s type
	if (new_pcd_tracker->get_geom_id().get_type() == 1203)
	  new_pcd_tracker->grab_geom_id().set_type(1204);

        // Convert and fill the earliest R0 timestamp
        const double first_anode_time = first_anode_timestamp[0] * TRACKER_TDC_TICK;
        new_pcd_tracker->set_anodic_time(first_anode_time);
        new_pcd_tracker->set_sigma_anodic_time(0.5*TRACKER_TDC_TICK);

        // Convert and fill the earliest bottom cathode timestamp (R5)
        if (first_bottom_cathode_timestamp != std::numeric_limits<int64_t>::max()) {
          const double first_bottom_cathode_time = first_bottom_cathode_timestamp * TRACKER_TDC_TICK;
	  const double bottom_cathode_drift_time = first_bottom_cathode_time - first_anode_time;
	  if (bottom_cathode_drift_time < _tracker_cathode_drift_time_max_) {
	    new_pcd_tracker->set_bottom_cathode_drift_time(bottom_cathode_drift_time);
	    new_pcd_tracker->set_sigma_bottom_cathode_drift_time(0.5*sqrt(2)*TRACKER_TDC_TICK);
	  }
	}

        // Convert and fill the earliest top cathode timestamp (R6)
        if (first_top_cathode_timestamp != std::numeric_limits<int64_t>::max()) {
          const double first_top_cathode_time = first_top_cathode_timestamp * TRACKER_TDC_TICK;
	  const double top_cathode_drift_time = first_top_cathode_time - first_anode_time;
	  if (top_cathode_drift_time < _tracker_cathode_drift_time_max_) {
	    new_pcd_tracker->set_top_cathode_drift_time(top_cathode_drift_time);
	    new_pcd_tracker->set_sigma_top_cathode_drift_time(0.5*sqrt(2)*TRACKER_TDC_TICK);
	  }
        }

	// Compute and store plasma propagation time
	const double pcd_ppt = new_pcd_tracker->get_plasma_propagation_time();
	if (datatools::is_valid(pcd_ppt)) {
	  const double pcd_bottom_time = new_pcd_tracker->get_bottom_cathode_drift_time();
	  const double pcd_top_time = new_pcd_tracker->get_top_cathode_drift_time();
	  const double z_norm = (pcd_bottom_time-pcd_top_time)/pcd_ppt;
	  if (std::fabs(z_norm) < 0.9) // skip bottom and top edge hit case, with bias on PPT
	    _tracker_cell_ppt_->Fill(snemo::datamodel::gg_num(new_pcd_tracker->get_geom_id()), pcd_ppt/CLHEP::microsecond);
	  _tracker_ppt_monitor_->Fill(first_anode_time/CLHEP::second, pcd_ppt/CLHEP::microsecond);
	}

        // Additional information into pCD tracker datatools::properties
        datatools::properties& pcd_tracker_hit_properties = new_pcd_tracker->grab_auxiliaries();

        // Convert and fill the earliest R[1-4] timestamp in properties
        for (int ANODE_Ri=1; ANODE_Ri<5; ANODE_Ri++) {
          if (first_anode_timestamp[ANODE_Ri] != std::numeric_limits<int64_t>::max()) {
            const double first_anode_ri_time = first_anode_timestamp[ANODE_Ri] * TRACKER_TDC_TICK;
            std::string ri_key = "R" + std::to_string(ANODE_Ri) + "_us";
            pcd_tracker_hit_properties.store_real(ri_key, (first_anode_ri_time-first_anode_time)/(CLHEP::microsecond));
            // std::string sigma_ri_key = "sigma_R" + std::to_string(ANODE_Ri) + "_us";
            // new_pcd_tracker->grab_auxiliaries().store_real(sigma_ri_key, 0.5*sqrt(2)*TRACKER_TDC_TICK);
          }
        }

	// -> store UDD's parent hit index
        pcd_tracker_hit_properties.store(_udd_parent_tag_, a_udd_tracker_hit->get_hit_id());

	// -> store pCD's children hit index
        datatools::properties& udd_tracker_hit_properties = a_udd_tracker_hit->grab_auxiliaries();
        udd_tracker_hit_properties.store(_pcd_children_tag_, new_pcd_tracker->get_hit_id());

        // Append the new pCD tracker hit
        pcd_tracker_hits_.push_back(new_pcd_tracker);

        if (datatools::logger::is_trace(get_logging_priority()))
          new_pcd_tracker->tree_dump(std::clog);
        // new_pcd_tracker->print_tree(std::clog);
      }

      // std::sort(pcd_tracker_hits_.begin(), pcd_tracker_hits_.end(),
      // 		[](const auto & hit1, const auto & hit2){return (snemo::datamodel::gg_num(hit1->get_geom_id()) < snemo::datamodel::gg_num(hit2->get_geom_id()));});
    }

    // Clusterize precalibrate tracker hits from UDD informations:
    void udd2pcd_module::basic_tracker_clusterisation(snemo::datamodel::precalibrated_data & pcd_data_,
						      snemo::datamodel::clusterized_precalibrated_data & cpcd_data_) {

      const double TRACKER_CLUSTERISATION_RADIUS2_THRES = _tracker_basic_cluster_radius_threshold_*_tracker_basic_cluster_radius_threshold_;
      const double TRACKER_CLUSTERISATION_DELTAT_THRES = _tracker_basic_cluster_deltat_threshold_;

      // Temporary storage of clusters = vector of cluster
      // (with 1 cluster = vector of tracker hit index)
      std::vector<std::vector<int>> pcd_tracker_hit_clusters;

      // Retrieve pCD calorimeter hits
      auto & pcd_calo_hits = pcd_data_.calorimeter_hits();

      // Retrieve pCD tracker hits
      auto & pcd_tracker_hits = pcd_data_.tracker_hits();

      // Iterate over all tracker hits
      for (size_t pcd_tracker_hit_index=0; pcd_tracker_hit_index<pcd_tracker_hits.size(); pcd_tracker_hit_index++) {

        auto & pcd_tracker_hit = pcd_tracker_hits.at(pcd_tracker_hit_index).get();

        // Storage of cluster indexe(s) (identified from previous iteration of this loop)
        // in which at least 1 tracker hit will match the time/space neighboring criteria
        // with respect to the current pcd_tracker_hit. If one or more cluster will be there,
        // they will have to be merged!
        std::vector<size_t> matching_cluster_indexes;

        // Retrieve time/space data
        const double & pcd_tracker_anode_time = pcd_tracker_hit.get_anodic_time();
        const geomtools::geom_id & pcd_tracker_geomid = pcd_tracker_hit.get_geom_id();
        const uint32_t & pcd_tracker_side  = pcd_tracker_geomid.get(1);
        const uint32_t & pcd_tracker_row   = pcd_tracker_geomid.get(3);
        const uint32_t & pcd_tracker_layer = pcd_tracker_geomid.get(2);

        // Iterate over all existing cluster
        for (size_t cluster_index=0; cluster_index<pcd_tracker_hit_clusters.size(); cluster_index++) {

          // Retrieve the vector of tracker hit indexes
          const std::vector<int> & cluster_pcd_tracker_hit_indexes = pcd_tracker_hit_clusters.at(cluster_index);

          // Iterate over all cells from the current cluster
          for (const int & cluster_pcd_tracker_hit_index : cluster_pcd_tracker_hit_indexes) {

            const auto & cluster_pcd_tracker_hit = pcd_tracker_hits.at(cluster_pcd_tracker_hit_index).get();

            // Retrieve time/space data
            const double & cluster_pcd_tracker_anode_time = cluster_pcd_tracker_hit.get_anodic_time();
            const geomtools::geom_id & cluster_pcd_tracker_geomid = cluster_pcd_tracker_hit.get_geom_id();
            const uint32_t & cluster_pcd_tracker_side  = cluster_pcd_tracker_geomid.get(1);
            const uint32_t & cluster_pcd_tracker_layer = cluster_pcd_tracker_geomid.get(2);
            const uint32_t & cluster_pcd_tracker_row   = cluster_pcd_tracker_geomid.get(3);

            // Now perform time/space comparison of pcd_tracker_hit with cluster_pcd_tracker_hit

            // 1) skip if tracker hits are not on the same side
            if (pcd_tracker_side != cluster_pcd_tracker_side)
              continue;

            // 2) compute and perform space correlation
            const int delta_row = cluster_pcd_tracker_row - pcd_tracker_row;
            const int delta_layer = cluster_pcd_tracker_layer - pcd_tracker_layer;
            const float delta_radius = delta_row*delta_row + delta_layer*delta_layer;

            if (delta_radius > TRACKER_CLUSTERISATION_RADIUS2_THRES)
              continue;

            // 3) compute and perform time correlation
            const double delta_anode_time = cluster_pcd_tracker_anode_time - pcd_tracker_anode_time;

            if (abs(delta_anode_time) > TRACKER_CLUSTERISATION_DELTAT_THRES)
              continue;

            // if we reach this part, pcd_tracker_hit and cluster_pcd_tracker_hit
            // are considered as neighbor: pcd_tracker_hit will be add in the cluster
            matching_cluster_indexes.push_back(cluster_index);

            break;

          } // for (cluster_pcd_tracker_hit_index)

        } // for (cluster_index)

        // if pcd_tracker_hit does not matching any cluster, we will
        // create a new cluster and fill it with the index of the hit
        if (matching_cluster_indexes.size() == 0) {
          std::vector<int> new_pcd_tracker_hit_cluster;
          new_pcd_tracker_hit_cluster.push_back(pcd_tracker_hit_index);
          pcd_tracker_hit_clusters.push_back(new_pcd_tracker_hit_cluster);
        }

        // if pcd_tracker_hit is matching only 1 single cluster,
        // we just add the index of the tracker hit in the cluster
        else if (matching_cluster_indexes.size() == 1) {
          const size_t matching_cluster_index = matching_cluster_indexes.front();
          pcd_tracker_hit_clusters[matching_cluster_index].push_back(pcd_tracker_hit_index);
        }

        // if pcd_tracker_hit is matching several cluster, we add the index
        // of the current tracker hit in the first matching cluster, then
        // we merge (and erase) all other clusters into the first one
        else {
          const size_t matching_cluster_index = matching_cluster_indexes.front();
          pcd_tracker_hit_clusters[matching_cluster_index].push_back(pcd_tracker_hit_index);

          for (size_t cluster_i=matching_cluster_indexes.size()-1; cluster_i>0; --cluster_i) {

            const size_t & cluster_index = matching_cluster_indexes[cluster_i];

            for (const int & tracker_index : pcd_tracker_hit_clusters[cluster_index])
              pcd_tracker_hit_clusters[matching_cluster_index].push_back(tracker_index);

            pcd_tracker_hit_clusters.erase(pcd_tracker_hit_clusters.begin() + cluster_index);
          }

        }

      } // for (pcd_tracker_hit_index)

      DT_LOG_DEBUG(get_logging_priority(), pcd_tracker_hit_clusters.size() << " cluster(s) identified");

      // Now that the clusterization is performed, analyse each cluster
      // to perform an association with calorimeter hits (and retrive
      // candidates of reference time to compute anode drift time)
      // and compute also various other observables

      // std::vector<std::vector<int>> pcd_tracker_hit_clusters;

      int pcd_cluster_id = 0;

      for (size_t pcd_cluster_i=0; pcd_cluster_i<pcd_tracker_hit_clusters.size(); pcd_cluster_i++) {

        // Retrieve the vector of tracker hit indexes
        const std::vector<int> & cluster_pcd_tracker_hit_indexes = pcd_tracker_hit_clusters.at(pcd_cluster_i);

	// Skip cluster with single cell
	if (cluster_pcd_tracker_hit_indexes.size() == 1)
	  continue;

	auto new_precalibrated_cluster = datatools::make_handle<snemo::datamodel::precalibrated_cluster>();
	new_precalibrated_cluster->set_cluster_id(cpcd_data_.size());

	std::array<int,5> cluster_first_anode_indexes;
	cluster_first_anode_indexes.fill(-1);
	std::array<double,5> cluster_first_anode_times;
	cluster_first_anode_times.fill(std::numeric_limits<double>::max());
        double cluster_last_anode_time = std::numeric_limits<double>::lowest();
        double cluster_mean_anode_time = 0;
	// uint32_t cluster_tracker_side = 0;
        uint32_t cluster_tracker_row_min = 112;
        uint32_t cluster_tracker_row_max = 0;
        uint32_t cluster_tracker_layer_min = 9;
        uint32_t cluster_tracker_layer_max = 0;
        // double cluster_tracker_height_min = +1;
        // double cluster_tracker_height_max = -1;

        // Iterate over all cells of the current cluster
        for (const int & cluster_pcd_tracker_hit_index : cluster_pcd_tracker_hit_indexes) {

	  const auto & cluster_pcd_tracker_hit_handle = pcd_tracker_hits.at(cluster_pcd_tracker_hit_index);
	  new_precalibrated_cluster->tracker_hits().push_back(cluster_pcd_tracker_hit_handle);

	  const auto & cluster_pcd_tracker_hit = cluster_pcd_tracker_hit_handle.get();
          const double anode_time = cluster_pcd_tracker_hit.get_anodic_time();

          if (anode_time < cluster_first_anode_times[0]) {
	    cluster_first_anode_indexes[4] = cluster_first_anode_indexes[3];
            cluster_first_anode_times[4] = cluster_first_anode_times[3];
	    cluster_first_anode_indexes[3] = cluster_first_anode_indexes[2];
            cluster_first_anode_times[3] = cluster_first_anode_times[2];
	    cluster_first_anode_indexes[2] = cluster_first_anode_indexes[1];
            cluster_first_anode_times[2] = cluster_first_anode_times[1];
	    cluster_first_anode_indexes[1] = cluster_first_anode_indexes[0];
            cluster_first_anode_times[1] = cluster_first_anode_times[0];
	    cluster_first_anode_indexes[0] = cluster_pcd_tracker_hit_index;
            cluster_first_anode_times[0] = anode_time;
	  } else if (anode_time < cluster_first_anode_times[1]) {
	    cluster_first_anode_indexes[4] = cluster_first_anode_indexes[3];
            cluster_first_anode_times[4] = cluster_first_anode_times[3];
	    cluster_first_anode_indexes[3] = cluster_first_anode_indexes[2];
            cluster_first_anode_times[3] = cluster_first_anode_times[2];
	    cluster_first_anode_indexes[2] = cluster_first_anode_indexes[1];
            cluster_first_anode_times[2] = cluster_first_anode_times[1];
	    cluster_first_anode_indexes[1] = cluster_pcd_tracker_hit_index;
            cluster_first_anode_times[1] = anode_time;
	  } else if (anode_time < cluster_first_anode_times[2]) {
	    cluster_first_anode_indexes[4] = cluster_first_anode_indexes[3];
            cluster_first_anode_times[4] = cluster_first_anode_times[3];
	    cluster_first_anode_indexes[3] = cluster_first_anode_indexes[2];
            cluster_first_anode_times[3] = cluster_first_anode_times[2];
	    cluster_first_anode_indexes[2] = cluster_pcd_tracker_hit_index;
            cluster_first_anode_times[2] = anode_time;
	  } else if (anode_time < cluster_first_anode_times[3]) {
	    cluster_first_anode_indexes[4] = cluster_first_anode_indexes[3];
            cluster_first_anode_times[4] = cluster_first_anode_times[3];
	    cluster_first_anode_indexes[3] = cluster_pcd_tracker_hit_index;
            cluster_first_anode_times[3] = anode_time;
	  } else if (anode_time < cluster_first_anode_times[4]) {
	    cluster_first_anode_indexes[4] = cluster_pcd_tracker_hit_index;
            cluster_first_anode_times[4] = anode_time;
	  }

          if (anode_time > cluster_last_anode_time)
            cluster_last_anode_time = anode_time;
          cluster_mean_anode_time += anode_time;

          const geomtools::geom_id & cell_geom_id = cluster_pcd_tracker_hit.get_geom_id();

          // const uint32_t & cell_side = cell_geom_id.get(1);
          // cluster_tracker_side = cell_side;

          const uint32_t & cell_row = cell_geom_id.get(3);
          if (cell_row < cluster_tracker_row_min)
            cluster_tracker_row_min = cell_row;
          if (cell_row > cluster_tracker_row_max)
            cluster_tracker_row_max = cell_row;

          const uint32_t & cell_layer = cell_geom_id.get(2);
          if (cell_layer < cluster_tracker_layer_min)
            cluster_tracker_layer_min = cell_layer;
          if (cell_layer > cluster_tracker_layer_max)
            cluster_tracker_layer_max = cell_layer;

          // if ((tracker_hit.time_bottom_cathode>0) && (tracker_hit.time_top_cathode>0))
          //   {
          //    double bottom_drift = tracker_hit.time_bottom_cathode - tracker_hit.time_anode;
          //    double top_drift = tracker_hit.time_top_cathode - tracker_hit.time_anode;
          //    double plasma_drift = bottom_drift + top_drift;
          //    double tracker_z = -1 + bottom_drift * 2/plasma_drift;
          //    if (tracker_z < cluster_tracker_height_min)
          //      cluster_tracker_height_min = tracker_z;
          //    if (tracker_z > cluster_tracker_height_max)
          //      cluster_tracker_height_max = tracker_z;
          //   }

        } // for (cluster_pcd_tracker_hit_index)

        cluster_mean_anode_time /= (double)(cluster_pcd_tracker_hit_indexes.size());

	int cluster_first_anode_index = cluster_first_anode_indexes.front();
	double cluster_first_anode_time = cluster_first_anode_times.front();

	if (cluster_pcd_tracker_hit_indexes.size() >= cluster_first_anode_times.size()) {

	  // perform sanity check for better first anode estimate
	  const double cluster_tracker_size = cluster_pcd_tracker_hit_indexes.size();

	  for (size_t i=1; i<cluster_first_anode_times.size(); i++) {

	    const double deltat_first_anode = cluster_first_anode_times[i] - cluster_first_anode_times[i-1];

	    // data-driven separation of too early (but clusterized) tracker hit
	    if (cluster_tracker_size < 20.0*std::pow(deltat_first_anode/CLHEP::microsecond, -0.75)) {
	      cluster_first_anode_index = cluster_first_anode_indexes[i-1];
	      cluster_first_anode_time = cluster_first_anode_times[i-1];
	      break;
	    }
	  }

	  if (cluster_first_anode_index == -1) {
	    DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " using last available first_anode_time for cluster #" << new_precalibrated_cluster->get_cluster_id());
	    cluster_first_anode_index = cluster_first_anode_indexes.back();
	    cluster_first_anode_time = cluster_first_anode_times.back();
	  }

	}

        // Perform tracker/calorimeter association
        std::vector<int> cluster_calorimeter_index;
        std::vector<int> cluster_associated_calorimeter_index;

	// We will store the index of pcd calorimeter hit which is the closest
	// in time to the earliest anode time of tracker hits in the cluster
	// to be use as reference calo hit for tracker radius calibration.
        double deltat_cluster_first_anode_calo_min = std::numeric_limits<double>::max();
        int best_reference_pcd_calo_hit_index = -1;

        // Iterate over all calorimeter hits
        for (size_t pcd_calo_hit_index=0; pcd_calo_hit_index<pcd_calo_hits.size(); pcd_calo_hit_index++) {

          auto & pcd_calo_hit_handle = pcd_calo_hits.at(pcd_calo_hit_index);
          auto & pcd_calo_hit = pcd_calo_hit_handle.get();

          const double & calo_time = pcd_calo_hit.get_time();

          // perform calo/tracker time correlation
          const double deltat_cluster_first_anode_calo = cluster_first_anode_time - calo_time;
	  _deltat_cluster_calo_->Fill(snemo::datamodel::om_num(pcd_calo_hit.get_geom_id()), deltat_cluster_first_anode_calo/CLHEP::microsecond);

	  // if ((deltat_cluster_first_anode_calo > -0.85*CLHEP::microsecond) && (deltat_cluster_first_anode_calo < -0.83*CLHEP::microsecond))
          //   DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " " << pcd_calo_hit.get_geom_id());

          if (deltat_cluster_first_anode_calo > _tracker_basic_cluster_deltat_calo_max_) continue;
          if (deltat_cluster_first_anode_calo < _tracker_basic_cluster_deltat_calo_min_) continue;

          cluster_calorimeter_index.push_back(pcd_calo_hit_index);
	  new_precalibrated_cluster->calorimeter_hits().push_back(pcd_calo_hit_handle);

	  if ((std::fabs(deltat_cluster_first_anode_calo) < deltat_cluster_first_anode_calo_min) &&
	      (pcd_calo_hit.get_amplitude() < _tracker_basic_cluster_reference_calo_amplitude_threshold_)) {
            deltat_cluster_first_anode_calo_min = std::fabs(deltat_cluster_first_anode_calo);
            best_reference_pcd_calo_hit_index = pcd_calo_hit_index;
          }

          // const geomtools::geom_id & calo_geom_id = pcd_calo_hit.get_geom_id();

          // uint32_t calo_type = 0, calo_side = 0, calo_wall = 0, calo_column = 0; // , calo_row = 0;

          // switch (calo_geom_id.get_type()) {
          // case 1302: // MWALL case
          // case 1301:
          //   calo_type   = 0;
          //   calo_side   = calo_geom_id.get(1);
          //   calo_column = calo_geom_id.get(2);
          //   // calo_row    = calo_geom_id.get(3);
          //   break;
          // case 1232: // XWALL case
          // case 1231:
          //   calo_type   = 1;
          //   calo_side   = calo_geom_id.get(1);
          //   calo_wall   = calo_geom_id.get(2);
          //   calo_column = calo_geom_id.get(3);
          //   // calo_row    = calo_geom_id.get(4);
          //   break;
          // case 1252: // GVETO case
          // case 1251:
          //   // calo_type   = 2;
          //   // calo_side   = calo_geom_id.get(1);
          //   // calo_wall   = calo_geom_id.get(2);
          //   // calo_column = calo_geom_id.get(3);
	  //   continue;
          // }

          // unsigned int nb_space_association = 0;

          // // perform calo/tracker space correlation
          // for (const int & pcd_tracker_hit_index : cluster_pcd_tracker_hit_indexes) {

          //   const auto & pcd_tracker_hit = pcd_tracker_hits.at(pcd_tracker_hit_index).get();

          //   const geomtools::geom_id & cell_geom_id = pcd_tracker_hit.get_geom_id();
          //   const uint32_t & cell_side = cell_geom_id.get(1);
          //   const uint32_t & cell_row = cell_geom_id.get(3);
          //   const uint32_t & cell_layer = cell_geom_id.get(2);

          //   // Calo and tracker hit must be on same side
          //   if (calo_side != cell_side)
          //     continue;

          //   if (calo_type == 0) { // Handle MW case

          //     // Search association only within 2 last layers [7-8]
          //     if (cell_layer < 7)
          //       continue;

          //     // Cell's row value (in float) centered in front of the calo hit's column
          //     const float mw_cell_row = 0.667 + 5.8771579 * calo_column;
          //     if (abs(mw_cell_row - cell_row) > 5)
          //       continue;

          //     nb_space_association++;

          //   } else if (calo_type == 1) { // XW case
          //     // Mountain wall -> search association within 2 first rows [0-1]
          //     // Tunnel wall -> search association within 2 last rows [111-112]
          //     if (((calo_wall == 0) && (cell_row < 2)) || ((calo_wall == 1) && (cell_row > 110))) {
          //       // Column 0 -> search association within layers [0-4]
          //       // Column 1 -> search association within layers [4-8]
          //       if (((calo_column == 0) && (cell_layer < 5)) || ((calo_column == 1) && (cell_layer > 3)))
          //         nb_space_association++;
          //     }
          //   }

          // } // for (pcd_tracker_hit_index)

          // if (nb_space_association > 0)
          //   cluster_associated_calorimeter_index.push_back(pcd_calo_hit_index);

        } // for (pcd_calo_hit)

        DT_LOG_DEBUG(get_logging_priority(), "=> cluster #" << pcd_cluster_id << " with "
                     << cluster_pcd_tracker_hit_indexes.size() << " cells and "
                     << cluster_calorimeter_index.size() << " calorimeter hit(s) "
		     << "(ref pcd calo hit = " << best_reference_pcd_calo_hit_index << ")");

	datatools::properties & new_precalibrated_cluster_properties = new_precalibrated_cluster->grab_properties();

        if (best_reference_pcd_calo_hit_index != -1) {

          // // A candidate of calorimeter hit was found as reference time for this cluster
          // auto & pcd_calo_hit = pcd_calo_hits.at(best_reference_pcd_calo_hit_index).get();
          // const double & calo_time = pcd_calo_hit.get_time();

          // // Computation of anode drift time for all cells of the cluster

          // // Iterate over all cells of the current cluster
          // for (const int & cluster_pcd_tracker_hit_index : cluster_pcd_tracker_hit_indexes) {

          //   auto & pcd_tracker_hit = pcd_tracker_hits.at(cluster_pcd_tracker_hit_index).grab();

	  //   const double & anode_time = pcd_tracker_hit.get_anodic_time();
	  //   const double anode_drift_time = anode_time - calo_time;
	  //   pcd_tracker_hit.set_anodic_drift_time(anode_time - calo_time);

	  // } // for (cluster_pcd_tracker_hit_index)

	  new_precalibrated_cluster_properties.store_integer("reference_pcd_calo_index", best_reference_pcd_calo_hit_index);

        } // if (best_reference_pcd_calo_hit_index != -1)

	// store time information
	new_precalibrated_cluster_properties.store_integer("first_pcd_tracker_index", cluster_first_anode_index);
	new_precalibrated_cluster_properties.store_real("mean_anode_time", cluster_mean_anode_time);

	// store geometry of the bounding box
	new_precalibrated_cluster_properties.store_integer("tracker_row_min", cluster_tracker_row_min);
	new_precalibrated_cluster_properties.store_integer("tracker_row_max", cluster_tracker_row_max);
	new_precalibrated_cluster_properties.store_integer("tracker_layer_min", cluster_tracker_layer_min);
	new_precalibrated_cluster_properties.store_integer("tracker_layer_max", cluster_tracker_layer_max);

	cpcd_data_.push_back(new_precalibrated_cluster);

        /*******************************************************/
        /* 2023-03-05 FM: Final registration of clusterization */
        /* informations in the pCD bank                        */
        /*******************************************************/
        
        // Register clustering information in the pCD bank:
        // Tracker hits:
        for (int pcd_tracker_hit_index : cluster_pcd_tracker_hit_indexes) {
          snemo::datamodel::precalibrated_tracker_hit & mutable_pcd_tracker_hit = pcd_tracker_hits.at(pcd_tracker_hit_index).grab();
          datatools::properties & pcd_tracker_hit_properties = mutable_pcd_tracker_hit.grab_auxiliaries();
          if (not pcd_tracker_hit_properties.has_flag("pCD.clustering.clusterized")) {
            pcd_tracker_hit_properties.set_flag("pCD.clustering.clusterized");
            pcd_tracker_hit_properties.store_integer("pCD.clustering.cluster_id", pcd_cluster_id);
          } else {
            DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " tracker hit #" << pcd_tracker_hit_index << " is already tagged as clustered");
          }
        }
        
        // 2024-03-06 FM : !!! Duplicate clustered hits occur !!!
        
        // Calo hits:
        for (int pcd_calo_hit_index : cluster_calorimeter_index) {
          snemo::datamodel::precalibrated_calorimeter_hit & mutable_pcd_calo_hit = pcd_calo_hits.at(pcd_calo_hit_index).grab();
          datatools::properties & pcd_calo_hit_properties = mutable_pcd_calo_hit.grab_auxiliaries();
          if (not pcd_calo_hit_properties.has_flag("pCD.clustering.clusterized")) {
            pcd_calo_hit_properties.set_flag("pCD.clustering.clusterized");
	    datatools::properties::data::vint cluster_id;
	    cluster_id.push_back(pcd_cluster_id);
            pcd_calo_hit_properties.store("pCD.clustering.cluster_id", cluster_id);
            // pcd_calo_hit_properties.store_integer("pCD.clustering.cluster_id", pcd_cluster_id);
          } else {
	    datatools::properties::data::vint cluster_id;
	    pcd_calo_hit_properties.fetch("pCD.clustering.cluster_id", cluster_id);
	    cluster_id.push_back(pcd_cluster_id);
            pcd_calo_hit_properties.change("pCD.clustering.cluster_id", cluster_id);
            // DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " calo hit #" << pcd_calo_hit_index << " is already tagged as clustered");
          }
        }

        // for (int pcd_calo_hit_index : cluster_associated_calorimeter_index) {
        //   snemo::datamodel::precalibrated_calorimeter_hit & mutable_pcd_calo_hit = pcd_calo_hits.at(pcd_calo_hit_index).grab();
        //   datatools::properties & pcd_calo_hit_properties = mutable_pcd_calo_hit.grab_auxiliaries();
        //   if (not pcd_calo_hit_properties.has_flag("pCD.clustering.associated")) {
        //     pcd_calo_hit_properties.set_flag("pCD.clustering.associated");
        //   } else {
        //     // DT_LOG_WARNING(get_logging_priority(), _current_event_id_ << " calo hit #" << pcd_calo_hit_index << " is already tagged as associated");
        //   }
	//
        // }

	pcd_cluster_id++;

      } // for (pcd_cluster_i)

      // store unclusterized calorimeter hits
      for (auto & pcd_calo_hit : pcd_calo_hits) {
	const datatools::properties & pcd_calo_hit_properties = pcd_calo_hit->get_auxiliaries();
	if (pcd_calo_hit_properties.has_flag("pCD.clustering.clusterized")) {
	  _clusterized_calo_hits_->Fill(snemo::datamodel::om_num(pcd_calo_hit->get_geom_id()));
	  const int om_num = snemo::datamodel::om_num(pcd_calo_hit->get_geom_id());
	  _clusterized_calo_amplitude_spectrum_->Fill(om_num, -pcd_calo_hit->get_amplitude()/(1E-3 *CLHEP::volt));
	  _clusterized_calo_charge_spectrum_->Fill(om_num, -pcd_calo_hit->get_charge()/(1E-9*CLHEP::volt*CLHEP::second));
	} else {
	  cpcd_data_.unclusterized_calorimeter_hits().push_back(pcd_calo_hit);
	}
      }

      // store unclusterized tracker hits
      for (auto & pcd_tracker_hit : pcd_tracker_hits) {
	const datatools::properties & pcd_tracker_hit_properties = pcd_tracker_hit->get_auxiliaries();
	if (pcd_tracker_hit_properties.has_flag("pCD.clustering.clusterized")) {
	  const int gg_num = snemo::datamodel::gg_num(pcd_tracker_hit->get_geom_id());
	  _clusterized_anode_hits_->Fill(gg_num);
	  const bool has_bottom_cathode = pcd_tracker_hit->has_bottom_cathode_drift_time();
	  const bool has_top_cathode = pcd_tracker_hit->has_top_cathode_drift_time();
	  if (has_bottom_cathode && has_top_cathode) {
	    _clusterized_bottom_cathode_hits_->Fill(gg_num);
	    _clusterized_top_cathode_hits_->Fill(gg_num);
	    _clusterized_both_cathode_hits_->Fill(gg_num);
	  } else if (has_bottom_cathode) {
	    _clusterized_bottom_cathode_hits_->Fill(gg_num);
	  } else if (has_top_cathode) {
	    _clusterized_top_cathode_hits_->Fill(gg_num);
	  } // else has no cathode !
	} else {
	  cpcd_data_.unclusterized_tracker_hits().push_back(pcd_tracker_hit);
	}
      }

      /*******************************************************/
      /* 2023-03-05 FM: Final registration of clusterization */
      /* informations in the pCD bank                        */
      /*******************************************************/

      // Register number of clusters in the pCD bank:
      datatools::properties & pcd_data_properties = pcd_data_.grab_properties();
      pcd_data_properties.store_integer("pCD.clustering.nb_clusters", cpcd_data_.size());
      pcd_data_properties.store_integer("pCD.clustering.nb_unclustered_calo_hits", cpcd_data_.unclusterized_calorimeter_hits().size());
      pcd_data_properties.store_integer("pCD.clustering.nb_unclustered_tracker_hits", cpcd_data_.unclusterized_tracker_hits().size());

      // {
      // 	boost::property_tree::ptree opts;
      // 	opts.put("list_clusters", true);
      // 	opts.put("list_properties", true);
      // 	cpcd_data_.print_tree(std::cout, opts);
      // 	// cpcd_data_.print_tree();
      // }

      DT_LOG_DEBUG(get_logging_priority(), cpcd_data_.size() << " final cluster(s) stored");

    }

    void udd2pcd_module::process_tracker_impl(snemo::datamodel::unified_digitized_data & udd_data_,
                                              snemo::datamodel::precalibrated_data & pcd_data_,
					      snemo::datamodel::clusterized_precalibrated_data & cpcd_data_) {

      if (_tracker_pcd_algo_ == ALGO_TRACKER_BASIC_CLUSTER) {
        this->precalibrate_tracker_hits_earliest(udd_data_, pcd_data_.tracker_hits());
        this->basic_tracker_clusterisation(pcd_data_, cpcd_data_);
      }

      // iterate over precalibrated tracker hits to look for earliest/latest time

      for (const auto & pcd_tracker_hit : pcd_data_.tracker_hits()) {

	if (pcd_tracker_hit->has_anodic_time()) continue;

	const double & pcd_tracker_time = pcd_tracker_hit->get_anodic_time();
	if (pcd_tracker_time < _first_hit_time_in_event_)
	  _first_hit_time_in_event_ = pcd_tracker_time;
	if (pcd_tracker_time > _last_hit_time_in_event_)
	  _last_hit_time_in_event_ = pcd_tracker_time;

	if (pcd_tracker_hit->has_bottom_cathode_drift_time()) {
	  double pcd_tracker_cathode_time = pcd_tracker_time;
	  pcd_tracker_cathode_time += pcd_tracker_hit->get_bottom_cathode_drift_time();
	  if (pcd_tracker_cathode_time < _first_hit_time_in_event_)
	    _first_hit_time_in_event_ = pcd_tracker_cathode_time;
	  if (pcd_tracker_cathode_time > _last_hit_time_in_event_)
	    _last_hit_time_in_event_ = pcd_tracker_cathode_time;
	}

	if (pcd_tracker_hit->has_top_cathode_drift_time()) {
	  double pcd_tracker_cathode_time = pcd_tracker_time;
	  pcd_tracker_cathode_time += pcd_tracker_hit->get_top_cathode_drift_time();
	  if (pcd_tracker_cathode_time < _first_hit_time_in_event_)
	    _first_hit_time_in_event_ = pcd_tracker_cathode_time;
	  if (pcd_tracker_cathode_time > _last_hit_time_in_event_)
	    _last_hit_time_in_event_ = pcd_tracker_cathode_time;
	}

      }

    }

  }  // end of namespace processing

}  // end of namespace snemo

/********************************
 * OCD support : implementation *
 ********************************/

#include <datatools/object_configuration_description.h>

/** Opening macro for implementation
 *  @arg snemo::processing::udd2pcd_module the full class name
 *  @arg ocd_ is the identifier of the 'datatools::object_configuration_description'
 *            to be initialized (passed by mutable reference).
 */
DOCD_CLASS_IMPLEMENT_LOAD_BEGIN(snemo::processing::udd2pcd_module, ocd_) {
  ocd_.set_class_name("snemo::processing::udd2pcd_module");
  ocd_.set_class_description(
                             "A module that performs a precalibration of the unified digitized data (UDD) bank of the calorimeter and tracker data writing in the precalibrated data (pCD) bank");
  ocd_.set_class_library("falaise");
  // ocd_.set_class_documentation("");

  dpp::base_module::common_ocd(ocd_);

  {
    // Description of the 'UDD_label' configuration property :
    datatools::configuration_property_description& cpd = ocd_.add_property_info();
    cpd.set_name_pattern("UDD_label")
      .set_terse_description("The label/name of the 'unified digitized data' bank")
      .set_traits(datatools::TYPE_STRING)
      .set_mandatory(false)
      .set_long_description(
                            "This is the name of the bank to be used   \n"
                            "as the input unified  calorimeter and tracker hits.  \n")
      .set_default_value_string(snedm::labels::unified_digitized_data())
      .add_example(
                   "Use an alternative name for the 'unified digitized data' bank:: \n"
                   "                                \n"
                   "  UDD_label : string = \"UDD2\" \n"
                   "                                \n");
  }

  {
    // Description of the 'pCD_label' configuration property :
    datatools::configuration_property_description& cpd = ocd_.add_property_info();
    cpd.set_name_pattern("pCD_label")
      .set_terse_description("The label/name of the 'precalibrated data' bank")
      .set_traits(datatools::TYPE_STRING)
      .set_mandatory(false)
      .set_long_description(
                            "This is the name of the bank to be used    \n"
                            "as the output precalibrated calorimeter and tracker hits. \n")
      .set_default_value_string(snedm::labels::precalibrated_data())
      .add_example(
                   "Use an alternative name for the 'precalibrated data' bank:: \n"
                   "                                  \n"
                   "  pCD_label : string = \"pCD2\"   \n"
                   "                                  \n");
  }

  // Additionnal configuration hints :
  ocd_.set_configuration_hints(
                               "Here is a full configuration example in the \n"
                               "``datatools::properties`` ASCII format::    \n"
                               "                                            \n"
                               "  UDD_label    : string = \"UDD\"           \n"
                               "  pCD_label    : string = \"pCD\"           \n"
                               "                                            \n");

  ocd_.set_validation_support(true);
  ocd_.lock();
  return;
}
DOCD_CLASS_IMPLEMENT_LOAD_END()  // Closing macro for implementation

// Registration macro for class 'snemo::processing::udd2pcd_module' :
DOCD_CLASS_SYSTEM_REGISTRATION(snemo::processing::udd2pcd_module,
                               "snemo::processing::udd2pcd_module")

// end of falaise/snemo/processing/udd2pcd_module.cc
