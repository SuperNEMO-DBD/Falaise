// -*- mode: c++ ; -*-
/// \file falaise/snemo/processing/udd2pcd_module.h
/* Author(s) :    Guillaume Oliviero <g.oliviero@ucl.ac.uk>
 *                Emmanuel Chauveau <chauveau@cenbg.in2p3.fr>
 * Creation date: 2022-08-11
 * Last modified: 2024-03-20
 *
 * Description:
 *
 *   Unified Digitized Data to precalibrated data processing module
 *
 */

#ifndef FALAISE_SNEMO_PROCESSING_UDD2PCD_MODULE_H
#define FALAISE_SNEMO_PROCESSING_UDD2PCD_MODULE_H 1

// Standard library:
#include <map>
#include <string>
#include <vector>

// Third party:
// - Bayeux:
#include <dpp/base_module.h>
#include <datatools/event_id.h>
// - CLHEP
#include <CLHEP/Units/SystemOfUnits.h>

// This project :
#include <falaise/snemo/datamodels/calorimeter_digitized_hit.h>
#include <falaise/snemo/datamodels/clusterized_precalibrated_data.h>
#include <falaise/snemo/datamodels/precalibrated_calorimeter_hit.h>
#include <falaise/snemo/datamodels/precalibrated_data.h>
#include <falaise/snemo/datamodels/unified_digitized_data.h>
#include <falaise/snemo/processing/module.h>
#include <falaise/snemo/services/geometry.h>
#include <falaise/snemo/services/service_handle.h>

class TFile;
class TTree;
class TH1F;
class TH2F;

namespace geomtools {
  class manager;
}

namespace snemo {

  namespace processing {

    struct udd_tree_data {
      int run_number;
      int nb_events;
      int nb_triggers;
      int nb_caraco;
      int nb_ape;
      int nb_dave;
      double run_start;
      double run_duration;
      double first_event_time;
      double last_event_time;
    };

    /// \brief A processing module for UDD data to pCD tracker and calorimeter hits
    class udd2pcd_module : public dpp::base_module
    {

      enum calorimeter_precalibration_algorithm
      {
        ALGO_CALO_NONE          = 0,
        ALGO_CALO_FWMEASUREMENT = 1,
        ALGO_CALO_SWMEASUREMENT = 2
      };

      enum tracker_precalibration_algorithm
      {
        ALGO_TRACKER_NONE          = 0,
        ALGO_TRACKER_BASIC_CLUSTER = 1
      };

    public:
      /// Destructor
      virtual ~udd2pcd_module() { this->finalize(); }

      /// Initialization
      virtual void initialize(const datatools::properties& ps, datatools::service_manager& /*unused*/,
                              dpp::module_handle_dict_type& /*unused*/);

      /// Reset
      virtual void reset();

      /// Finalize
      void finalize();

      // Parse calorimeter sample pedestal database
      int parse_calo_pedestal_database(std::string database_path_);

      // Parse calorimeter amplitude threshold database
      int parse_calo_threshold_database(std::string database_path_);

      /// Data record processing
      virtual process_status process(datatools::things& event);

    private:

      /// Calorimeter waveform flagging
      void calorimeter_waveform_flagging(const snemo::datamodel::calorimeter_digitized_hit & udd_calo_hit_,
					 snemo::datamodel::precalibrated_calorimeter_hit & pcd_calo_hit_);

      /// Check if calo hit has signal
      bool calo_hit_has_signal(const snemo::datamodel::calorimeter_digitized_hit & udd_calo_hit_);

      /// Precalibrate calorimeter pedestal
      void precalibrate_calo_pedestal(const snemo::datamodel::calorimeter_digitized_hit & udd_calo_hit_);

      /// Precalibrate calorimeter pedestal (using first samples)
      void precalibrate_calo_pedestal_with_first_samples(const snemo::datamodel::calorimeter_digitized_hit & udd_calo_hit_);

      /// Precalibrate calorimeter hits with fwmeas
      void precalibrate_calo_hits_fwmeas(snemo::datamodel::unified_digitized_data & udd_data_,
                                         snemo::datamodel::PreCalibratedCalorimeterHitHdlCollection & calo_hits_);

      /// Precalibrate calorimeter hits with swmeas
      void precalibrate_calo_hits_swmeas(snemo::datamodel::unified_digitized_data & udd_data_,
                                         snemo::datamodel::PreCalibratedCalorimeterHitHdlCollection & calo_hits_);

      /// Precalibrate calorimeter hits with swmeas using pedestal subtraction
      void precalibrate_calo_hits_swmeas2(snemo::datamodel::unified_digitized_data & udd_data_,
                                         snemo::datamodel::PreCalibratedCalorimeterHitHdlCollection & calo_hits_);

      /// Main process calo function
      void process_calo_impl(snemo::datamodel::unified_digitized_data & udd_data_,
                             snemo::datamodel::precalibrated_data & pcd_data_);

      /// Precalibrated tracker hits
      void precalibrate_tracker_hits_earliest(snemo::datamodel::unified_digitized_data & udd_data_,
                                              snemo::datamodel::PreCalibratedTrackerHitHdlCollection& tracker_hits_);

      /// Basic tracker clusterisation
      void basic_tracker_clusterisation(snemo::datamodel::precalibrated_data & pcd_data_,
					snemo::datamodel::clusterized_precalibrated_data & cpcd_data_);

      /// Main process tracker function
      void process_tracker_impl(snemo::datamodel::unified_digitized_data & udd_data_,
                                snemo::datamodel::precalibrated_data & pcd_data_,
                                snemo::datamodel::clusterized_precalibrated_data & cpcd_data_);

    private:

      // initialization members

      std::string _udd_input_tag_{};  //!< The label of the unified digitized bank
      std::string _pcd_output_tag_{}; //!< The label of the precalibrated data bank
      std::string _cpcd_output_tag_{}; //!< The label of the cluserized precalibrated data bank

      std::string _udd_parent_tag_;
      std::string _pcd_children_tag_;

      double _udd2pcd_end_time_;
      bool _udd2pcd_end_time_reached_;

      calorimeter_precalibration_algorithm _calo_pcd_algo_;

      double _calo_adc2volt_;
      double _calo_sampling_period_;
      double _calo_postrigger_time_;
      bool _calo_discard_empty_waveform_;
      bool _calo_discard_waveform_;

      bool        _calo_save_waveform_;
      std::string _calo_save_waveform_path_;
      std::string _calo_save_waveform_format_;

      std::string _calo_pedestal_database_;
      bool        _calo_subtract_pedestal_;
      std::vector<std::vector<double>> _calo_pedestal_;
      int         _calo_baseline_nsamples_;
      double      _calo_baseline_rms_max_;

      bool _calo_apply_threshold_;
      double _calo_default_threshold_;
      std::string _calo_threshold_database_;
      std::vector<double> _calo_threshold_;

      int16_t _calo_charge_nsamples_;
      int16_t _calo_charge_nsamples_before_peak_;
      int16_t _calo_charge_nsamples_before_cfd_;
      int16_t _calo_charge_sample_max_;
      double  _calo_time_cfd_ratio_;

      tracker_precalibration_algorithm _tracker_pcd_algo_;
      double _tracker_basic_cluster_radius_threshold_;
      double _tracker_basic_cluster_deltat_threshold_;
      double _tracker_basic_cluster_deltat_calo_min_;
      double _tracker_basic_cluster_deltat_calo_max_;
      double _tracker_basic_cluster_reference_calo_amplitude_threshold_;
      double _tracker_cathode_drift_time_max_;

      std::string _output_filename_;
      TFile* _output_file_;

      TTree*        _udd_tree_;
      udd_tree_data _udd_tree_data_;

      TH1F* _time_width_histo_;

      double _calo_pedestal_sum_[712][1024];
      double _calo_pedestal_stats_[712][1024];
      TH2F *_calo_pedestal_histo_;
      TH2F *_calo_pedestal_sum_histo_;
      TH2F *_calo_pedestal_stats_histo_;

      TH2F *_calo_baseline_mean_;
      TH2F *_calo_baseline_rms_;
      TH2F *_calo_amplitude_spectrum_;
      TH2F *_calo_charge_spectrum_;

      TH2F* _tracker_cell_ppt_;
      TH2F* _tracker_ppt_monitor_;

      TH2F* _deltat_cluster_calo_;
      TH1F* _clusterized_calo_hits_;
      TH2F *_clusterized_calo_amplitude_spectrum_;
      TH2F *_clusterized_calo_charge_spectrum_;
      TH1F* _clusterized_anode_hits_;
      TH1F* _clusterized_both_cathode_hits_;
      TH1F* _clusterized_bottom_cathode_hits_;
      TH1F* _clusterized_top_cathode_hits_;

      // processing members

      datatools::event_id _current_event_id_;
      double _first_hit_time_in_event_;
      double _last_hit_time_in_event_;

      // Macro to automate the registration of the module :
      DPP_MODULE_REGISTRATION_INTERFACE(udd2pcd_module)

    };

  }  // end of namespace processing

}  // end of namespace snemo

/***************************
 * OCD support : interface *
 ***************************/

#include <datatools/ocd_macros.h>

// @arg snemo::processing::udd2pcd_module the name the registered class
DOCD_CLASS_DECLARATION(snemo::processing::udd2pcd_module)

#endif  // FALAISE_SNEMO_PROCESSING_UDD2PCD_MODULE_H

// end of falaise/snemo/processing/udd2pcd_module.h
