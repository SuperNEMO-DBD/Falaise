// -*- mode: c++ ; -*-
/// \file falaise/snemo/processing/pcd2cd_module.h
/* Author(s) :    Emmanuel Chauveau <chauveau@cenbg.in2p3.fr>
 * Creation date: 2023-09-21
 * Last modified: 2023-09-21
 *
 * Description:
 *
 *   Precalibrated data to calibrated data processing module
 *
 */

#ifndef FALAISE_SNEMO_PROCESSING_PCD2CD_MODULE_H
#define FALAISE_SNEMO_PROCESSING_PCD2CD_MODULE_H 1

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
#include <falaise/snemo/datamodels/event_header.h>
#include <falaise/snemo/datamodels/precalibrated_data.h>
#include <falaise/snemo/datamodels/clusterized_precalibrated_data.h>
#include <falaise/snemo/datamodels/calibrated_data.h>
#include <falaise/snemo/datamodels/precalibrated_data.h>
// #include <falaise/snemo/datamodels/clusterized_calibrated_data.h>
#include <falaise/snemo/datamodels/tracker_clustering_data.h>
#include <falaise/snemo/processing/module.h>
#include <falaise/snemo/services/geometry.h>
#include <falaise/snemo/services/service_handle.h>

class TFile;
class TH1F;
class TH2F;

namespace geomtools {
  class manager;
}


namespace snemo {

  namespace processing {

    /// \brief A processing module for pCD data to pCD tracker and calorimeter hits
    class pcd2cd_module : public dpp::base_module {

      enum calorimeter_energy_calibration_method {
	CALO_ENERGY_NONE           = 0,
	CALO_ENERGY_200MV          = 1,
	CALO_ENERGY_POL0_TABLE     = 2,
	CALO_ENERGY_POL1_TABLE     = 3
      };

      enum calorimeter_time_calibration_method {
	CALO_TIME_NONE             = 0,
	CALO_TIME_T0_TABLE         = 1
      };

      enum tracker_time_calibration_method {
	TRACKER_TIME_NONE          = 0,
	TRACKER_TIME_T0_TABLE      = 1
      };

      enum tracker_radius_calibration_method {
	TRACKER_RADIUS_NONE        = 0,
	TRACKER_RADIUS_FALAISE     = 1,
	TRACKER_RADIUS_MANU        = 2
      };

      enum tracker_height_calibration_method {
	TRACKER_HEIGHT_NONE        = 0,
	TRACKER_HEIGHT_LINEAR_R5R6 = 1,
	TRACKER_HEIGHT_NON_LINEAR_R5R6 = 2
      };

    public:
      /// Destructor
      virtual ~pcd2cd_module() { this->finalize(); }

      /// Initialization
      virtual void initialize(const datatools::properties& ps, datatools::service_manager& /*unused*/,
                              dpp::module_handle_dict_type& /*unused*/);

      /// Reset
      virtual void reset();

      /// Finalize
      void finalize();

      /// Data record processing
      virtual process_status process(datatools::things& event);

    private:

      /// Parse calibration constants from a database file
      int parse_calibration_constants (std::string path_, std::vector<double> & constants_);
      int parse_calibration_constants (std::string path_, std::vector<std::vector<double>> & constants_);

      /// Calibrate calorimeter hit
      bool calibrate_calo_hit(snemo::datamodel::precalibrated_calorimeter_hit & pcd_calo_hit_,
			      snemo::datamodel::calibrated_calorimeter_hit & cd_calo_hit_);

      /// Main process calo function
      void process_calo_impl();

      /// Calibrate tracker radius
      void calibrate_tracker_radius(const snemo::datamodel::precalibrated_tracker_hit & pcd_tracker_hit_,
				    snemo::datamodel::calibrated_tracker_hit & cd_tracker_hit_);

      /// Calibrate tracker height
      void calibrate_tracker_height(const snemo::datamodel::precalibrated_tracker_hit & pcd_tracker_hit_,
				    snemo::datamodel::calibrated_tracker_hit & cd_tracker_hit_);

      /// Calibrate tracker hit
      bool calibrate_tracker_hit(snemo::datamodel::precalibrated_tracker_hit & pcd_tracker_hit_,
				 snemo::datamodel::calibrated_tracker_hit & cd_tracker_hit_);

      /// Main process tracker function
      void process_tracker_impl();

    private:
      snemo::service_handle<snemo::geometry_svc> geoManager{};  //!< The geometry manager

      std::string _eh_input_tag_{};   //!< The label of the event header data bank
      std::string _pcd_input_tag_{};   //!< The label of the precalibrated data bank
      std::string _cpcd_input_tag_{}; //!< The label of the clusterized precalibrated data bank

      std::string _cd_output_tag_{};   //!< The label of the calibrated data bank
      std::string _tcd_output_tag_{};  //!< The label of the tracker clustering data bank
      // std::string _ccd_output_tag_{};  //!< The label of the clusterized calibrated data bank

      std::string _pcd_parent_tag_;
      std::string _cd_children_tag_;

      // global acces to event header
      snemo::datamodel::event_header * _eh_data_;
      datatools::event_id _event_id_;

      // global access to input data
      snemo::datamodel::precalibrated_data                   *_pcd_data_;
      const snemo::datamodel::clusterized_precalibrated_data *_cpcd_data_;

      // global access to output data
      snemo::datamodel::calibrated_data                *_cd_data_;
      // snemo::datamodel::clusterized_calibrated_data *_ccd_data_;
      snemo::datamodel::tracker_clustering_data        *_tcd_data_;

      std::vector<double> _cluster_reference_time_;
      double _event_time_;

      calorimeter_energy_calibration_method _pcd2cd_calo_energy_method_;
      std::vector<std::vector<double>> _pcd2cd_calo_energy_constants_;
      std::vector<double> _pcd2cd_calo_energy_thresholds_;

      calorimeter_time_calibration_method   _pcd2cd_calo_time_method_;
      std::vector<double> _pcd2cd_calo_t0_constants_;

      tracker_time_calibration_method _pcd2cd_tracker_time_method_;
      std::vector<double> _pcd2cd_tracker_anode_t0_constants_;
      std::vector<double> _pcd2cd_tracker_bottom_cathode_t0_constants_;
      std::vector<double> _pcd2cd_tracker_top_cathode_t0_constants_;

      tracker_radius_calibration_method _pcd2cd_tracker_radius_method_;

      tracker_height_calibration_method _pcd2cd_tracker_height_method_;
      double _pcd2cd_tracker_height_effective_;
      double _pcd2cd_tracker_height_offset_;
      double _pcd2cd_tracker_height_deceleration_;
      bool   _pcd2cd_tracker_height_skip_short_ppt_;
      double _pcd2cd_tracker_height_short_ppt_cut_;
      double _pcd2cd_tracker_height_error_;
      bool   _pcd2cd_tracker_height_use_single_cathode_;
      double _pcd2cd_tracker_height_single_cathode_sigma_a_;
      double _pcd2cd_tracker_height_single_cathode_sigma_b_;

      std::vector<double> _pcd2cd_tracker_ppt_constants_;

      std::string _output_filename_;
      TFile* _output_file_;

      TH1F *_raw_deltat_cluster_calo_;
      TH1F *_calibrated_deltat_cluster_calo_;

      TH2F *_calo_energy_spectrum_;

      TH2F* _tracker_cell_normalized_ppt_;
      // TH2F* _tracker_height_normalized_ppt_;
      TH2F* _tracker_cell_anode_drift_time_;

      // Macro to automate the registration of the module :
      DPP_MODULE_REGISTRATION_INTERFACE(pcd2cd_module)

    };

  }  // end of namespace processing

}  // end of namespace snemo

/***************************
 * OCD support : interface *
 ***************************/

#include <datatools/ocd_macros.h>

// @arg snemo::processing::pcd2cd_module the name the registered class
DOCD_CLASS_DECLARATION(snemo::processing::pcd2cd_module)

#endif  // FALAISE_SNEMO_PROCESSING_PCD2CD_MODULE_H

// end of falaise/snemo/processing/pcd2cd_module.h
