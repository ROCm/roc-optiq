// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_db_compute.h"
#include <charconv>
#include <cstring>

namespace RocProfVis
{
namespace DataModel
{
	static const std::unordered_map<rocprofvis_db_compute_use_case_enum_t, std::string> SupportedUseCases{
		{kRPVComputeFetchListOfWorkloads, "Fetch list of workloads" },
		{kRPVComputeFetchWorkloadRooflineCeiling,  "Fetch roofline ceilings of a workload" },
		{kRPVComputeFetchWorkloadTopKernels, "Fetch top kernels by duration of a workload" },
		{kRPVComputeFetchWorkloadKernelsList, "Fetch list of kernels in a workload" },
		{kRPVComputeFetchWorkloadMetricsDefinition, "Fetch list of metrics in a workload" },
		{kRPVComputeFetchKernelRooflineIntensities, "Fetch roofline intensities of a kernel" },
		{kRPVComputeFetchKernelMetricCategoriesList, "Fetch list of metric categories in a kernel" },
		{kRPVComputeFetchMetricCategoryTablesList, "Fetch list of tables in a category" },
		{kRPVComputeFetchMetricValues, "Fetch kernel aggregated values of metrics"},
		{kRPVComputeFetchKernelMetricsMatrix, "Fetch kernel metrics matrix with pivoted metric columns"},
		{kRPVComputeFetchWorkloadMetricValueNames, "Fetch distinct value names per metric in a workload"},
		{kRPVComputeFetchMetricValuesByWorkload, "Fetch workload aggregated values of metrics"},
		{kRPVComputeFetchKernelSourceFiles, "Fetch source files for a kernel"},
		{kRPVComputeFetchSourceFileSourceLines, "Fetch source lines for a source file"},
		{kRPVComputeFetchKernelCodeObjects, "Fetch code objects for a kernel"},
		{kRPVComputeFetchKernelInstructionLines, "Fetch all ISA lines for a kernel"},
		{kRPVComputeFetchKernelInstructionSourceLines, "Fetch instruction-to-source-line mappings for a kernel"},
		{kRPVComputeFetchKernelPcSampleStates, "Fetch all PC sampling states for a kernel"},
		{kRPVComputeFetchKernelPcSampleStallReasons, "Fetch all PC sampling stall reasons for a kernel"},
		{kRPVComputeFetchKernelPcSampleStallReasonLookups, "Fetch all PC sampling stall reason lookups for a kernel"},
		{kRPVComputeFetchKernelSymbols, "Fetch all kernel symbols for a kernel"},
		{kRPVComputeFetchKernelInstructionTypeLookups, "Fetch instruction types for a kernel"},
		{kRPVComputeFetchKernelInstructionSamples, "Fetch instruction samples for a kernel"},
		{kRPVComputeFetchKernelInstructionSampleLookups, "Fetch instruction sample types for a kernel"},
		{kRPVComputeFetchWorkloadSourceFiles, "Fetch source files for a workload"},
		{kRPVComputeFetchWorkloadSourceLinePcSampleStates, "Fetch source-line PC sampling states for a workload"},
		{kRPVComputeFetchWorkloadSourceLinePcSampleStallReasons, "Fetch source-line PC sampling stall reasons for a workload"},
		{kRPVComputeFetchWorkloadSourceLinePcSampleStallReasonLookups, "Fetch source-line PC sampling stall reason lookups for a workload"},
		{kRPVComputeFetchMetadata, "Fetch compute profiler metadata"}
	};

	static const std::unordered_map<std::string, rocprofvis_db_compute_column_enum_t> ColumnNameToEnum {
		{"workload_id", kRPVComputeColumnWorkloadId},
		{"workload_name", kRPVComputeColumnWorkloadName},
		{"workload_sub_name", kRPVComputeColumnWorkloadSubName},
		{"sys_info_extdata", kRPVComputeColumnWorkloadSysInfo},
		{"profiling_config_extdata", kRPVComputeColumnWorkloadProfileConfig},
		{"memory_chart_layout_extdata", kRPVComputeColumnWorkloadMemoryChart},
		{"roofline_bench_extdata", kRPVComputeColumnWorkloadRooflineBenchBlob},
		{"kernel_uuid", kRPVComputeColumnKernelUUID},
		{"kernel_name", kRPVComputeColumnKernelName},
		{"dispatch_count", kRPVComputeColumnKernelsCount},
		{"duration_ns_sum", kRPVComputeColumnKernelDurationsSum},
		{"duration_ns_mean", kRPVComputeColumnKernelDurationsAvg},
		{"duration_ns_median", kRPVComputeColumnKernelDurationsMedian},
		{"duration_ns_min", kRPVComputeColumnKernelDurationsMin},
		{"duration_ns_max", kRPVComputeColumnKernelDurationsMax},
		{"has_isa_lines", kRPVComputeColumnKernelHasIsaLines},
		{"total_flops", kRPVComputeColumnRooflineTotalFlops},
		{"l1_cache_data", kRPVComputeColumnRooflineL1CacheData},
		{"l2_cache_data", kRPVComputeColumnRooflineL2CacheData},
		{"hbm_cache_data", kRPVComputeColumnRooflineHBMCacheData},
		{"lds_cache_data", kRPVComputeColumnRooflineLDSCacheData},
		{"l0_cache_data", kRPVComputeColumnRooflineL0CacheData},
		{"table_id", kRPVComputeColumnTableId},
		{"sub_table_id", kRPVComputeColumnSubTableId},
		{"entry_id", kRPVComputeColumnEntryId},
		{"table_name", kRPVComputeColumnMetricTableName},
		{"sub_table_name", kRPVComputeColumnMetricSubTableName},
		{"metric_id", kRPVComputeColumnMetricId},
		{"metric_name", kRPVComputeColumnMetricName},
		{"metric_description", kRPVComputeColumnMetricDescription},
		{"value_name", kRPVComputeColumnMetricValueName},
		{"value", kRPVComputeColumnMetricValue},
		{"unit", kRPVComputeColumnMetricUnit},
		{"__id", kRPVComputeColumnDynamicKernelUUID},
		{"source_file_uuid", kRPVComputeColumnPcSamplingSourceFileUuid},
		{"source_file_workload_id", kRPVComputeColumnPcSamplingSourceFileWorkloadId},
		{"source_file_path", kRPVComputeColumnPcSamplingSourceFilePath},
		{"source_file_md5_checksum", kRPVComputeColumnPcSamplingSourceFileMd5Checksum},
		{"source_line_uuid", kRPVComputeColumnPcSamplingSourceLineUuid},
		{"source_line_source_file_uuid", kRPVComputeColumnPcSamplingSourceLineSourceFileUuid},
		{"source_line_number", kRPVComputeColumnPcSamplingSourceLineNumber},
		{"source_line_content", kRPVComputeColumnPcSamplingSourceLineContent},
		{"code_object_uuid", kRPVComputeColumnPcSamplingCodeObjectUuid},
		{"code_object_workload_id", kRPVComputeColumnPcSamplingCodeObjectWorkloadId},
		{"code_object_pid", kRPVComputeColumnPcSamplingCodeObjectPid},
		{"code_object_id", kRPVComputeColumnPcSamplingCodeObjectId},
		{"code_object_load_base", kRPVComputeColumnPcSamplingCodeObjectLoadBase},
		{"instruction_line_uuid", kRPVComputeColumnPcSamplingInstructionLineUuid},
		{"instruction_line_kernel_symbol_uuid", kRPVComputeColumnPcSamplingInstructionLineKernelSymbolUuid},
		{"instruction_line_instruction_type_uuid", kRPVComputeColumnPcSamplingInstructionLineInstructionTypeUuid},
		{"instruction_line_code_object_offset", kRPVComputeColumnPcSamplingInstructionLineCodeObjectOffset},
		{"instruction_line_instruction", kRPVComputeColumnPcSamplingInstructionLineInstruction},
		{"instruction_line_instruction_type", kRPVComputeColumnPcSamplingInstructionLineInstructionType},
		{"kernel_symbol_uuid", kRPVComputeColumnPcSamplingKernelSymbolUuid},
		{"kernel_symbol_code_object_uuid", kRPVComputeColumnPcSamplingKernelSymbolCodeObjectUuid},
		{"kernel_symbol_kernel_uuid", kRPVComputeColumnPcSamplingKernelSymbolKernelUuid},
		{"kernel_symbol_code_object_offset", kRPVComputeColumnPcSamplingKernelSymbolCodeObjectOffset},
		{"instruction_source_line_uuid", kRPVComputeColumnPcSamplingInstructionSourceLineUuid},
		{"instruction_source_line_instruction_uuid", kRPVComputeColumnPcSamplingInstructionSourceLineInstructionUuid},
		{"instruction_source_line_source_line_uuid", kRPVComputeColumnPcSamplingInstructionSourceLineSourceLineUuid},
		{"instruction_source_line_frame_index", kRPVComputeColumnPcSamplingInstructionSourceLineFrameIndex},
		{"instruction_source_line_source_file_uuid", kRPVComputeColumnPcSamplingInstructionSourceLineSourceFileUuid},
		{"pc_sample_state_active_thread_percent", kRPVComputeColumnPcSampleStateActiveThreadPercent},
		{"pc_sample_state_wave_occupancy_percent", kRPVComputeColumnPcSampleStateWaveOccupancyPercent},
		{"pc_sample_state_dispatch_uuid", kRPVComputeColumnPcSampleStateDispatchUuid},
		{"pc_sample_state_source_line_uuid", kRPVComputeColumnPcSampleStateSourceLineUuid},
		{"pc_sample_stall_reason_lookup_uuid", kRPVComputeColumnPcSampleStallReasonLookupUuid},
		{"pc_sample_stall_reason_lookup_record_uuid", kRPVComputeColumnPcSampleStallReasonLookupRecordUuid},
		{"pc_sample_stall_reason_lookup_text", kRPVComputeColumnPcSampleStallReasonLookupText},
		{"instruction_type_lookup_uuid", kRPVComputeColumnPcSamplingInstructionTypeLookupUuid},
		{"instruction_type_lookup_text", kRPVComputeColumnPcSamplingInstructionTypeLookupText},
		{"instruction_sample_uuid", kRPVComputeColumnPcSamplingInstructionSampleUuid},
		{"instruction_sample_state_uuid", kRPVComputeColumnPcSamplingInstructionSampleStateUuid},
		{"instruction_sample_lookup_uuid", kRPVComputeColumnPcSamplingInstructionSampleLookupUuid},
		{"instruction_sample_count", kRPVComputeColumnPcSamplingInstructionSampleCount},
		{"instruction_sample_lookup_record_uuid", kRPVComputeColumnPcSamplingInstructionSampleLookupRecordUuid},
		{"instruction_sample_lookup_text", kRPVComputeColumnPcSamplingInstructionSampleLookupText},
		{"pc_sample_state_uuid", kRPVComputeColumnPcSampleStateUuid},
		{"pc_sample_state_instruction_uuid", kRPVComputeColumnPcSampleStateInstructionUuid},
		{"pc_sample_state_total_count", kRPVComputeColumnPcSampleStateTotalCount},
		{"pc_sample_state_issue_count", kRPVComputeColumnPcSampleStateIssueCount},
		{"pc_sample_state_stall_count", kRPVComputeColumnPcSampleStateStallCount},
		{"pc_sample_stall_reason_uuid", kRPVComputeColumnPcSampleStallReasonUuid},
		{"pc_sample_stall_reason_state_uuid", kRPVComputeColumnPcSampleStallReasonStateUuid},
		{"pc_sample_stall_reason_count", kRPVComputeColumnPcSampleStallReasonCount},
		{"compute_version", kRPVComputeColumnMetadataComputeVersion},
		{"git_version", kRPVComputeColumnMetadataGitVersion},
		{"schema_version", kRPVComputeColumnMetadataSchemaVersion},
	};

	static const std::unordered_map<std::string, rocprofvis_db_compute_column_enum_t> RooflineBenchParamToEnum{
		{"HBMBw", kRPVComputeColumnWorkloadRooflineBenchHBMBw},
		{"L2Bw", kRPVComputeColumnWorkloadRooflineBenchL2Bw},
		{"L1Bw", kRPVComputeColumnWorkloadRooflineBenchL1Bw},
		{"LDSBw", kRPVComputeColumnWorkloadRooflineBenchLDSBw},
		{"L0Bw", kRPVComputeColumnWorkloadRooflineBenchL0Bw},
		{"MFMAF4Flops", kRPVComputeColumnWorkloadRooflineBenchMFMAF4Flops},
		{"MFMAF6Flops", kRPVComputeColumnWorkloadRooflineBenchMFMAF6Flops},
		{"MFMAF8Flops", kRPVComputeColumnWorkloadRooflineBenchMFMAF8Flops},
		{"FP16Flops", kRPVComputeColumnWorkloadRooflineBenchFP16Flops},
		{"MFMAF16Flops", kRPVComputeColumnWorkloadRooflineBenchMFMAF16Flops},
		{"MFMABF16Flops", kRPVComputeColumnWorkloadRooflineBenchMFMABF16Flops},
		{"FP32Flops", kRPVComputeColumnWorkloadRooflineBenchFP32Flops},
		{"MFMAF32Flops", kRPVComputeColumnWorkloadRooflineBenchMFMAF32Flops},
		{"FP64Flops", kRPVComputeColumnWorkloadRooflineBenchFP64Flops},
		{"MFMAF64Flops", kRPVComputeColumnWorkloadRooflineBenchMFMAF64Flops},
		{"I8Ops", kRPVComputeColumnWorkloadRooflineBenchI8Ops},
		{"MFMAI8Ops", kRPVComputeColumnWorkloadRooflineBenchMFMAI8Ops},
		{"I32Ops", kRPVComputeColumnWorkloadRooflineBenchI32Ops},
		{"I64Ops", kRPVComputeColumnWorkloadRooflineBenchI64Ops},
	};

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeListOfWorkloads(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		(void) num;
		(void) params;
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if(IsVersionGreaterOrEqual("1.2.0"))
        {
			query_out = "SELECT ";
			query_out += "workload_id, ";
			query_out += "name as workload_name, ";
			query_out += "sub_name as workload_sub_name, ";
			query_out += "sys_info_extdata, ";
			query_out += "profiling_config_extdata ";
      if (m_db != nullptr && m_db->m_has_memory_chart_layout_extdata)
		  {
			  query_out += ", memory_chart_layout_extdata ";
		  }
			query_out += "FROM ";
			query_out += "compute_workload";
            result = kRocProfVisDmResultSuccess;
		}
		return result;
	}
	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadRooflineCeiling(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamWorkloadId)
			{
				query_out = "SELECT roofline_bench_extdata FROM compute_workload WHERE workload_id = ";
				query_out += params[0].param_str;
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}
	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadTopKernels(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {

		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamWorkloadId)
			{
				const bool has_isa_schema = IsVersionGreaterOrEqual("2.2.0");
				query_out =
					"SELECT "
					"compute_kernel.kernel_uuid AS kernel_uuid,"
					"compute_kernel.workload_id AS workload_id,"
					"compute_workload.name AS workload_name,"
					"compute_kernel.kernel_name AS kernel_name,"
					"compute_dispatch.dispatch_id AS dispatch_id,"
					"(compute_dispatch.end_timestamp - compute_dispatch.start_timestamp) AS duration_ns,";
				if (has_isa_schema)
				{
					query_out += "CASE WHEN isa.kernel_uuid IS NULL THEN 0 ELSE 1 END AS has_isa_lines ";
				}
				else
				{
					query_out += "0 AS has_isa_lines ";
				}
				query_out +=
					"FROM compute_dispatch "
					"JOIN compute_kernel "
					"ON compute_dispatch.kernel_uuid = compute_kernel.kernel_uuid "
					"JOIN compute_workload "
					"ON compute_kernel.workload_id = compute_workload.workload_id ";
				if (has_isa_schema)
				{
					query_out +=
						"LEFT JOIN ("
						"SELECT DISTINCT ks.kernel_uuid "
						"FROM compute_kernel_symbol ks "
						"JOIN compute_instruction_line il "
						"ON il.kernel_symbol_uuid = ks.kernel_symbol_uuid"
						") isa ON isa.kernel_uuid = compute_kernel.kernel_uuid ";
				}
				query_out += "WHERE compute_workload.workload_id = ";
				query_out += params[0].param_str;
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;

	}
	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadKernelsList(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamWorkloadId)
			{
				query_out = "SELECT ";
				query_out += "kernel_uuid,  ";
				query_out += "workload_id,  ";
				query_out += "kernel_name  ";
				query_out += "FROM  ";
				query_out += "compute_kernel ";
				query_out += "WHERE workload_id = ";
				query_out += params[0].param_str;
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadMetricsDefinition(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamWorkloadId)
			{
				query_out = "SELECT ";
				query_out += "workload_id, ";
				query_out += "name as metric_name, ";
				query_out += "description as metric_description, ";
				query_out += "substr(metric_id, 0, instr(metric_id, '.')) as table_id, ";
				query_out += "metric_id as sub_table_id, "; //parsed in callback method
				query_out += "metric_id as entry_id, "; //parsed in callback method
				query_out += "table_name, ";
				query_out += "sub_table_name, ";
				query_out += "unit ";
				query_out += "FROM compute_metric_definition ";
				query_out += "WHERE workload_id = ";
				query_out += params[0].param_str;
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadMetricValueNames(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			if (num == 2 && params != nullptr &&
				params[0].param_type == kRPVComputeParamWorkloadId &&
				params[1].param_type == kRPVComputeParamMetricId)
			{
				query_out = "SELECT DISTINCT value_name FROM ";
				query_out += IsVersionGreaterOrEqual("1.3.0") ? "compute_workload_metric_value " : "compute_metric_value ";
				std::string in_query;
				auto metric_lookup_it = m_db->m_metric_uuid_lookup.find(
					std::atol(params[0].param_str));
				if (metric_lookup_it != m_db->m_metric_uuid_lookup.end())
				{
					for (const auto& [metric_id, metric_uuid] : metric_lookup_it->second)
					{
						if (metric_id.find(params[1].param_str) == 0)
						{
							if (!in_query.empty())
							{
								in_query += ",";
							}
							in_query += std::to_string(metric_uuid);
						}
					}
				}
				query_out += in_query.empty()
					? "WHERE 0"
					: "WHERE metric_uuid IN(" + in_query + ")";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	static bool read_compute_id(const char* text, uint64_t& id)
	{
		if (text == nullptr)
		{
			return false;
		}
		const char* end = text + std::strlen(text);
		const std::from_chars_result conversion = std::from_chars(text, end, id);
		return conversion.ec == std::errc() && conversion.ptr == end;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelRooflineIntensities(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out = "WITH AVG_D AS (SELECT AVG(end_timestamp - start_timestamp), kernel_uuid FROM compute_dispatch WHERE kernel_uuid = ";
				query_out += std::to_string(kernel_id);
				query_out += " GROUP BY kernel_uuid)";
				query_out += " SELECT ";
				query_out += " K.kernel_uuid, ";
				query_out += " K.kernel_name, ";
				query_out += " total_flops, ";
				query_out += " l1_cache_data, ";
				query_out += " l2_cache_data, ";
				query_out += " hbm_cache_data ";
				if (IsVersionGreaterOrEqual("1.4.0"))
				{ 
					query_out += ", lds_cache_data ";
				}
				if (IsVersionGreaterOrEqual("2.0.0"))
				{
					query_out += ", l0_cache_data ";
				}
				if (IsVersionGreaterOrEqual("1.3.0"))
				{
					query_out += " FROM compute_kernel_roofline_data CRD ";	
				}
				else
				{
					query_out += " FROM compute_roofline_data CRD ";
				}
				query_out += " INNER JOIN AVG_D ON CRD.kernel_uuid = AVG_D.kernel_uuid ";
				query_out += " INNER JOIN compute_kernel K ON AVG_D.kernel_uuid = K.kernel_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	bool ComputeQueryFactory::JoinKernelIds(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, std::string& ids_out) {
		bool valid = num > 0 && params != nullptr;
		ids_out.clear();
		for (uint32_t i = 0; valid && i < num; i++)
		{
			uint64_t kernel_id = 0;
			valid = params[i].param_type == kRPVComputeParamKernelId &&
			        read_compute_id(params[i].param_str, kernel_id);
			if (valid)
			{
				if (i > 0) ids_out += ",";
				ids_out += std::to_string(kernel_id);
			}
		}
		return valid;
	}

	static bool read_workload_id(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
	                             uint64_t& workload_id)
	{
		return num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamWorkloadId &&
		       read_compute_id(params[0].param_str, workload_id);
	}

	static constexpr char SOURCE_FILE_COLUMNS[] =
		"sf.source_file_uuid AS source_file_uuid, "
		"sf.workload_id AS source_file_workload_id, "
		"COALESCE(sf.file_path, '') AS source_file_path, "
		"COALESCE(sf.md5_checksum, '') AS source_file_md5_checksum ";

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelSourceFiles(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			std::string kernel_ids;
			if (JoinKernelIds(num, params, kernel_ids))
			{
				// Files a kernel's instructions reach through any inline frame.
				query_out = "SELECT DISTINCT ks.kernel_uuid AS kernel_uuid, ";
				query_out += SOURCE_FILE_COLUMNS;
				query_out +=
					"FROM compute_source_file sf "
					"JOIN compute_source_line sl ON sl.source_file_uuid = sf.source_file_uuid "
					"JOIN compute_instruction_source_line isl ON isl.source_line_uuid = sl.source_line_uuid "
					"JOIN compute_instruction_line il ON il.instruction_uuid = isl.instruction_uuid "
					"JOIN compute_kernel_symbol ks ON ks.kernel_symbol_uuid = il.kernel_symbol_uuid "
					"WHERE ks.kernel_uuid IN (" + kernel_ids + ") ORDER BY kernel_uuid, source_file_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadSourceFiles(
		rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
		rocprofvis_dm_string_t& query_out)
	{
		if (!IsVersionGreaterOrEqual("2.2.0"))
		{
			return kRocProfVisDmResultNotSupported;
		}
		uint64_t workload_id = 0;
		if (!read_workload_id(num, params, workload_id))
		{
			return kRocProfVisDmResultInvalidParameter;
		}

		query_out = "SELECT ";
		query_out += SOURCE_FILE_COLUMNS;
		query_out += "FROM compute_source_file sf WHERE sf.workload_id = " +
			std::to_string(workload_id) + " ORDER BY source_file_uuid";
		return kRocProfVisDmResultSuccess;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelSymbols(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out =
					"SELECT kernel_symbol_uuid, "
					"code_object_uuid AS kernel_symbol_code_object_uuid, "
					"kernel_uuid AS kernel_symbol_kernel_uuid, "
					"COALESCE(code_object_offset, 0) AS kernel_symbol_code_object_offset "
					"FROM compute_kernel_symbol WHERE kernel_uuid = ";
				query_out += std::to_string(kernel_id);
				query_out += " ORDER BY code_object_offset, kernel_symbol_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeSourceFileSourceLines(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamSourceFileUuid)
			{
				query_out =
					"SELECT source_line_uuid, "
					"source_file_uuid AS source_line_source_file_uuid, "
					"COALESCE(line_number, 0) AS source_line_number, "
					"COALESCE(content, '') AS source_line_content FROM compute_source_line "
					"WHERE source_file_uuid = ";
				query_out += params[0].param_str;
				// Lines without a number come first, reported as line 0. They carry no
				// text to show; a sample state may still be owned by one.
				query_out += " ORDER BY COALESCE(line_number, 0), source_line_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelCodeObjects(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out =
					"SELECT DISTINCT co.code_object_uuid, "
					"co.workload_id AS code_object_workload_id, "
					"COALESCE(co.pid, 0) AS code_object_pid, "
					"COALESCE(co.code_object_id, 0) AS code_object_id, "
					"COALESCE(co.load_base, 0) AS code_object_load_base "
					"FROM compute_code_object_store co "
					"JOIN compute_kernel_symbol ks ON ks.code_object_uuid = co.code_object_uuid "
					"WHERE ks.kernel_uuid = ";
				query_out += std::to_string(kernel_id);
				query_out += " ORDER BY co.code_object_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelInstructionLines(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out =
					"SELECT il.instruction_uuid AS instruction_line_uuid, "
					"il.kernel_symbol_uuid AS instruction_line_kernel_symbol_uuid, "
					"il.instruction_type_uuid AS instruction_line_instruction_type_uuid, "
					"COALESCE(il.code_object_offset, 0) AS instruction_line_code_object_offset, "
					"COALESCE(il.instruction, '') AS instruction_line_instruction, "
					"COALESCE(it.text, '') AS instruction_line_instruction_type "
					"FROM compute_instruction_line il "
					"JOIN compute_kernel_symbol ks ON ks.kernel_symbol_uuid = il.kernel_symbol_uuid "
					"LEFT JOIN compute_instruction_type_lookup it ON "
					"it.instruction_type_lookup_uuid = il.instruction_type_uuid "
					"WHERE ks.kernel_uuid = ";
				query_out += std::to_string(kernel_id);
				query_out += " ORDER BY il.kernel_symbol_uuid, il.code_object_offset, il.instruction_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelInstructionSourceLines(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out =
					"SELECT isl.instruction_source_line_uuid, "
					"isl.instruction_uuid AS instruction_source_line_instruction_uuid, "
					// Every inline frame is returned so a chain has no gaps. A frame whose
					// line number is unknown keeps its file and reports line UUID 0.
					"CASE WHEN COALESCE(sl.line_number, 0) > 0 THEN isl.source_line_uuid "
					"ELSE 0 END AS instruction_source_line_source_line_uuid, "
					"COALESCE(isl.frame_index, 0) AS instruction_source_line_frame_index, "
					"sl.source_file_uuid AS instruction_source_line_source_file_uuid "
					"FROM compute_instruction_source_line isl "
					"JOIN compute_instruction_line il ON il.instruction_uuid = isl.instruction_uuid "
					"JOIN compute_source_line sl ON sl.source_line_uuid = isl.source_line_uuid "
					"JOIN compute_kernel_symbol ks ON ks.kernel_symbol_uuid = il.kernel_symbol_uuid "
					"WHERE ks.kernel_uuid = ";
				query_out += std::to_string(kernel_id);
				query_out += " ORDER BY isl.instruction_uuid, isl.frame_index";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	bool ComputeQueryFactory::HasPcSourceLineOwner() {
		return IsVersionGreaterOrEqual("2.5.0") &&
			(m_db == nullptr || m_db->m_has_pc_source_line_uuid);
	}

	static constexpr char KERNEL_SAMPLE_STATE_JOINS[] =
		"JOIN compute_instruction_line il ON il.instruction_uuid = s.instruction_uuid "
		"JOIN compute_kernel_symbol ks ON ks.kernel_symbol_uuid = il.kernel_symbol_uuid "
		"WHERE ks.kernel_uuid = ";

	static constexpr char STALL_REASONS_SELECT[] =
		"SELECT r.pc_sample_stall_reason_uuid, "
		"r.pc_sample_state_uuid AS pc_sample_stall_reason_state_uuid, "
		"r.pc_sample_stall_reason_lookup_uuid, "
		"COALESCE(r.count, 0) AS pc_sample_stall_reason_count "
		"FROM compute_pc_sample_stall_reason r ";

	static constexpr char STALL_REASON_LOOKUPS_SELECT[] =
		"SELECT DISTINCT l.pc_sample_stall_reason_lookup_uuid "
		"AS pc_sample_stall_reason_lookup_record_uuid, "
		"COALESCE(l.text, '') AS pc_sample_stall_reason_lookup_text "
		"FROM compute_pc_sample_stall_reason_lookup l "
		"JOIN compute_pc_sample_stall_reason r ON "
		"r.pc_sample_stall_reason_lookup_uuid = l.pc_sample_stall_reason_lookup_uuid ";

	static std::string workload_source_line_states_clause(uint64_t workload_id)
	{
		return "FROM compute_pc_sample_state s "
			"JOIN compute_source_line sl ON sl.source_line_uuid = s.source_line_uuid "
			"JOIN compute_source_file sf ON sf.source_file_uuid = sl.source_file_uuid "
			"WHERE sf.workload_id = " + std::to_string(workload_id);
	}

	std::string ComputeQueryFactory::PcSampleStateCountColumns() const
	{
		std::string columns =
			"COALESCE(s.total_count, 0) AS pc_sample_state_total_count, "
			"s.issue_count AS pc_sample_state_issue_count, "
			"s.stall_count AS pc_sample_state_stall_count, ";
		columns += m_db == nullptr || m_db->m_has_pc_active_thread_percent
			? "s.active_thread_percent"
			: "NULL";
		columns += " AS pc_sample_state_active_thread_percent, ";
		columns += m_db == nullptr || m_db->m_has_pc_wave_occupancy_percent
			? "s.wave_occupancy_percent"
			: "NULL";
		columns += " AS pc_sample_state_wave_occupancy_percent, "
			"COALESCE(s.dispatch_uuid, 0) AS pc_sample_state_dispatch_uuid, ";
		return columns;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelPcSampleStates(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out = "SELECT s.pc_sample_state_uuid, "
					"s.instruction_uuid AS pc_sample_state_instruction_uuid, ";
				query_out += PcSampleStateCountColumns();
				query_out += "0 AS pc_sample_state_source_line_uuid FROM compute_pc_sample_state s ";
				query_out += KERNEL_SAMPLE_STATE_JOINS;
				query_out += std::to_string(kernel_id);
				query_out += " ORDER BY pc_sample_state_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelPcSampleStallReasons(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out = STALL_REASONS_SELECT;
				query_out += "JOIN compute_pc_sample_state s ON s.pc_sample_state_uuid = r.pc_sample_state_uuid ";
				query_out += KERNEL_SAMPLE_STATE_JOINS;
				query_out += std::to_string(kernel_id);
				query_out += " ORDER BY pc_sample_stall_reason_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelPcSampleStallReasonLookups(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("2.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out = STALL_REASON_LOOKUPS_SELECT;
				query_out += "JOIN compute_pc_sample_state s ON s.pc_sample_state_uuid = r.pc_sample_state_uuid ";
				query_out += KERNEL_SAMPLE_STATE_JOINS;
				query_out += std::to_string(kernel_id);
				query_out += " ORDER BY pc_sample_stall_reason_lookup_record_uuid";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadSourceLinePcSampleStates(
		rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
		rocprofvis_dm_string_t& query_out)
	{
		if (!HasPcSourceLineOwner())
		{
			return kRocProfVisDmResultNotSupported;
		}
		uint64_t workload_id = 0;
		if (!read_workload_id(num, params, workload_id))
		{
			return kRocProfVisDmResultInvalidParameter;
		}

		query_out = "SELECT s.pc_sample_state_uuid, 0 AS pc_sample_state_instruction_uuid, ";
		query_out += PcSampleStateCountColumns();
		query_out += "s.source_line_uuid AS pc_sample_state_source_line_uuid ";
		query_out += workload_source_line_states_clause(workload_id);
		query_out += " ORDER BY pc_sample_state_uuid";
		return kRocProfVisDmResultSuccess;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadSourceLinePcSampleStallReasons(
		rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
		rocprofvis_dm_string_t& query_out)
	{
		if (!HasPcSourceLineOwner())
		{
			return kRocProfVisDmResultNotSupported;
		}
		uint64_t workload_id = 0;
		if (!read_workload_id(num, params, workload_id))
		{
			return kRocProfVisDmResultInvalidParameter;
		}

		query_out = STALL_REASONS_SELECT;
		query_out += "WHERE r.pc_sample_state_uuid IN (SELECT s.pc_sample_state_uuid ";
		query_out += workload_source_line_states_clause(workload_id);
		query_out += ") ORDER BY pc_sample_stall_reason_uuid";
		return kRocProfVisDmResultSuccess;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeWorkloadSourceLinePcSampleStallReasonLookups(
		rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
		rocprofvis_dm_string_t& query_out)
	{
		if (!HasPcSourceLineOwner())
		{
			return kRocProfVisDmResultNotSupported;
		}
		uint64_t workload_id = 0;
		if (!read_workload_id(num, params, workload_id))
		{
			return kRocProfVisDmResultInvalidParameter;
		}

		query_out = STALL_REASON_LOOKUPS_SELECT;
		query_out += "WHERE r.pc_sample_state_uuid IN (SELECT s.pc_sample_state_uuid ";
		query_out += workload_source_line_states_clause(workload_id);
		query_out += ") ORDER BY pc_sample_stall_reason_lookup_record_uuid";
		return kRocProfVisDmResultSuccess;
	}

    rocprofvis_dm_result_t
    ComputeQueryFactory::GetComputeKernelInstructionTypeLookups(
        rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
        rocprofvis_dm_string_t& query_out)
    {
        rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
        if(IsVersionGreaterOrEqual("2.2.0"))
        {
            result = kRocProfVisDmResultInvalidParameter;
            uint64_t kernel_id = 0;
            if(num == 1 && params != nullptr &&
               params[0].param_type == kRPVComputeParamKernelId &&
               read_compute_id(params[0].param_str, kernel_id))
            {
                if(m_db != nullptr && !m_db->m_has_instruction_type_lookups)
                {
                    query_out = "SELECT NULL AS instruction_type_lookup_uuid, "
                                "NULL AS instruction_type_lookup_text WHERE 0";
                }
                else
                {
                    query_out =
                        "SELECT DISTINCT l.instruction_type_lookup_uuid, "
                        "COALESCE(l.text, '') AS instruction_type_lookup_text "
                        "FROM compute_instruction_type_lookup l "
                        "JOIN compute_instruction_line il ON il.instruction_type_uuid = "
                        "l.instruction_type_lookup_uuid "
                        "JOIN compute_kernel_symbol ks ON ks.kernel_symbol_uuid = "
                        "il.kernel_symbol_uuid "
                        "WHERE ks.kernel_uuid = ";
                    query_out += std::to_string(kernel_id);
                    query_out += " ORDER BY l.instruction_type_lookup_uuid";
                }
                result = kRocProfVisDmResultSuccess;
            }
        }
        return result;
    }

    rocprofvis_dm_result_t
    ComputeQueryFactory::GetComputeKernelInstructionSamples(
        rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
        rocprofvis_dm_string_t& query_out)
    {
        rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
        if(IsVersionGreaterOrEqual("2.2.0"))
        {
            result = kRocProfVisDmResultInvalidParameter;
            uint64_t kernel_id = 0;
            if(num == 1 && params != nullptr &&
               params[0].param_type == kRPVComputeParamKernelId &&
               read_compute_id(params[0].param_str, kernel_id))
            {
                if(m_db != nullptr && !m_db->m_has_instruction_sample_tables)
                {
                    query_out = "SELECT NULL AS instruction_sample_uuid, "
                                "NULL AS instruction_sample_state_uuid, "
                                "NULL AS instruction_sample_lookup_uuid, "
                                "NULL AS instruction_sample_count WHERE 0";
                }
                else
                {
                    query_out =
                        "SELECT sm.instruction_sample_uuid, "
                        "sm.pc_sample_state_uuid AS instruction_sample_state_uuid, "
                        "sm.instruction_sample_lookup_uuid, ";
                    query_out += m_db == nullptr || m_db->m_has_instruction_sample_count
                                     ? "sm.count"
                                     : "NULL";
                    query_out += " AS instruction_sample_count "
                                 "FROM compute_instruction_sample sm "
                                 "JOIN compute_pc_sample_state s ON "
                                 "s.pc_sample_state_uuid = sm.pc_sample_state_uuid "
                                 "JOIN compute_instruction_line il ON "
                                 "il.instruction_uuid = s.instruction_uuid "
                                 "JOIN compute_kernel_symbol ks ON ks.kernel_symbol_uuid "
                                 "= il.kernel_symbol_uuid "
                                 "WHERE ks.kernel_uuid = ";
                    query_out += std::to_string(kernel_id);
                    query_out += " ORDER BY sm.instruction_sample_uuid";
                }
                result = kRocProfVisDmResultSuccess;
            }
        }
        return result;
    }

    rocprofvis_dm_result_t
    ComputeQueryFactory::GetComputeKernelInstructionSampleLookups(
        rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
        rocprofvis_dm_string_t& query_out)
    {
        rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
        if(IsVersionGreaterOrEqual("2.2.0"))
        {
            result = kRocProfVisDmResultInvalidParameter;
            uint64_t kernel_id = 0;
            if(num == 1 && params != nullptr &&
               params[0].param_type == kRPVComputeParamKernelId &&
               read_compute_id(params[0].param_str, kernel_id))
            {
                if(m_db != nullptr && !m_db->m_has_instruction_sample_tables)
                {
                    query_out = "SELECT NULL AS instruction_sample_lookup_record_uuid, "
                                "NULL AS instruction_sample_lookup_text WHERE 0";
                }
                else
                {
                    query_out = "SELECT DISTINCT l.instruction_sample_lookup_uuid "
                                "AS instruction_sample_lookup_record_uuid, "
                                "COALESCE(l.text, '') AS instruction_sample_lookup_text "
                                "FROM compute_instruction_sample_lookup l "
                                "JOIN compute_instruction_sample sm ON "
                                "sm.instruction_sample_lookup_uuid = "
                                "l.instruction_sample_lookup_uuid "
                                "JOIN compute_pc_sample_state s ON "
                                "s.pc_sample_state_uuid = sm.pc_sample_state_uuid "
                                "JOIN compute_instruction_line il ON il.instruction_uuid "
                                "= s.instruction_uuid "
                                "JOIN compute_kernel_symbol ks ON ks.kernel_symbol_uuid "
                                "= il.kernel_symbol_uuid "
                                "WHERE ks.kernel_uuid = ";
                    query_out += std::to_string(kernel_id);
                    query_out += " ORDER BY l.instruction_sample_lookup_uuid";
                }
                result = kRocProfVisDmResultSuccess;
            }
        }
        return result;
    }

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeMetadata(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		(void) num;
		(void) params;
		query_out =
			"SELECT "
			"COALESCE(compute_version, '') AS compute_version, "
			"COALESCE(git_version, '') AS git_version, "
			"COALESCE(schema_version, '') AS schema_version "
			"FROM compute_metadata "
			"LIMIT 1";
		return kRocProfVisDmResultSuccess;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelMetricCategoriesList(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 1 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out = "SELECT ";
				query_out += "substr(metric_id, 0, instr(metric_id, '.')) as table_id, ";
				query_out += "table_name ";
				if (IsVersionGreaterOrEqual("1.3.0"))
				{
					query_out += " FROM compute_kernel_metric_view ";
				}
				else
				{
					query_out += " FROM compute_metric_view ";
				}
				query_out += "WHERE kernel_uuid = ";
				query_out += std::to_string(kernel_id);
				query_out += " GROUP BY table_name";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeMetricCategoryTablesList(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			uint64_t kernel_id = 0;
			if (num == 2 && params != nullptr && params[0].param_type == kRPVComputeParamKernelId &&
			    params[1].param_type == kRPVComputeParamMetricId &&
			    read_compute_id(params[0].param_str, kernel_id))
			{
				query_out = "SELECT ";
				query_out += "metric_id as sub_table_id, "; //parsed in callback method
				query_out += "sub_table_name ";
				if (IsVersionGreaterOrEqual("1.3.0"))
				{
					query_out += " FROM compute_kernel_metric_view ";
				}
                else
				{
					query_out += " FROM compute_metric_view ";
				}
				query_out += "WHERE kernel_uuid = ";
				query_out += std::to_string(kernel_id);
				query_out += " AND metric_id LIKE '";
				query_out += params[1].param_str;
				query_out += "%' GROUP BY table_name";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	MetricIdFormat ComputeQueryFactory::ClassifyMetricIdFormat(const std::string& s) {
		size_t first = s.find('.');
		if (first == std::string::npos) return MetricIdFormat::Other;

		size_t second = s.find('.', first + 1);

		if (second == std::string::npos) {
			if (first > 0 && first < s.size() - 1)
				return MetricIdFormat::XY;
		} else {
			if (first > 0 &&
				second > first + 1 &&
				second < s.size() - 1 &&
				s.find('.', second + 1) == std::string::npos)
				return MetricIdFormat::XYZ;
		}

		return MetricIdFormat::Other;
	}

	std::string ComputeQueryFactory::SanitizeMetricValueName(const std::string& name) {
		std::string temp;
		temp.reserve(name.length() + 10);

		// Check if the name is purely numeric (handles 0-127 case)
        bool is_numeric = !name.empty() && std::all_of(name.begin(), name.end(),
			[](unsigned char c) { return std::isdigit(c) != 0; });
		if (is_numeric) {
			temp = "mv_" + name; // Prefix numeric names with 'mv_' for "metric value"
		} else {
			temp = name;
		}

		// Convert to lowercase and replace spaces/special chars with underscores
		std::string result;
		result.reserve(temp.length());
		for (unsigned char c : temp) {
          if (std::isalnum(c)) {
				result += static_cast<char>(std::tolower(c));
			} else {
				result += '_';
			}
		}

		return result;
	}

rocprofvis_dm_result_t ComputeQueryFactory::GetComputeKernelMetricsMatrix(
	rocprofvis_db_num_of_params_t num,
	rocprofvis_db_compute_params_t params,
	rocprofvis_dm_string_t& query)
{
	rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
	if (IsVersionGreaterOrEqual("1.2.0"))
	{
		result = kRocProfVisDmResultInvalidParameter;
		std::string workload_id;
		int         sort_column_index = 2;
		std::string sort_order        = "DESC";

		std::vector<std::pair<std::string,std::string>> metric_selectors;
		std::unordered_map<size_t,std::string> column_filters;

		size_t last_filter_column_index = 0;

		// -----------------------------
		// Parse parameters
		// -----------------------------
		for(size_t i = 0; i < num; i++)
		{
			if(params[i].param_type == kRPVComputeParamWorkloadId)
			{
				workload_id = params[i].param_str;
			}
			else if(params[i].param_type == kRPVComputeParamMetricSelector)
			{
				std::string selector = params[i].param_str;

				size_t colon_pos = selector.find(':');
				if(colon_pos != std::string::npos)
				{
					std::string metric_id  = selector.substr(0, colon_pos);
					std::string value_name = selector.substr(colon_pos + 1);

					std::transform(value_name.begin(), value_name.end(),
						value_name.begin(),
						[](unsigned char c) -> char { return static_cast<char>(std::tolower(c)); });

					metric_selectors.emplace_back(metric_id, value_name);
				}
			}
			else if(params[i].param_type == kRPVComputeParamSortColumnIndex)
			{
				sort_column_index = std::atoi(params[i].param_str);
			}
			else if(params[i].param_type == kRPVComputeParamSortColumnOrder)
			{
				std::string order = params[i].param_str;

				std::transform(order.begin(), order.end(),
					order.begin(),
					[](unsigned char c) -> char { return static_cast<char>(std::toupper(c)); });

				sort_order = (order == "ASC") ? "ASC" : "DESC";
			}
			else if(params[i].param_type == kRPVComputeParamFilterColumnIndex)
			{
				last_filter_column_index = std::stoull(params[i].param_str);
			}
			else if(params[i].param_type == kRPVComputeParamFilterExpression)
			{
				column_filters[last_filter_column_index] = params[i].param_str;
			}
		}

		if(!workload_id.empty())
		{
			std::vector<std::pair<std::string, rocprofvis_db_data_type_t>> column_names = {
				{"__id",kRPVDataTypeInt},
				{"kernel_name",kRPVDataTypeString},
				{"duration_ns_sum",kRPVDataTypeInt},
				{"dispatch_count",kRPVDataTypeInt}
				};


			for(const auto& [metric_id,value_name] : metric_selectors)
			{
				std::string metric_alias = metric_id;
				std::replace(metric_alias.begin(), metric_alias.end(), '.', '_');

				std::string sanitized_value_name = SanitizeMetricValueName(value_name);

				std::string column_name =
					"metric_" + metric_alias + "_" + sanitized_value_name;

				column_names.push_back({ column_name, kRPVDataTypeDouble});
			}

			// -----------------------------
			// Build JSON plan
			// -----------------------------
			jt::Json plan;
			plan.setObject();

			plan["type"] = "compute_kernel_metrics_matrix";
			plan["workload_id"] = std::stoull(workload_id);
			plan["sort_column_index"] = sort_column_index;
			plan["sort_order"] = sort_order;

			// metric selectors
			jt::Json metrics;
			metrics.setArray();

			for(const auto& [metric_id,value_name] : metric_selectors)
			{
				jt::Json m;
				m.setObject();

				m["metric_id"]  = metric_id;
				m["value_name"] = value_name;

				metrics.getArray().push_back(std::move(m));
			}

			plan["metric_selectors"] = std::move(metrics);

			// column names
			jt::Json cols;
			cols.setArray();

			for(const auto& name : column_names)
			{
				cols.getArray().push_back(jt::Json(name.first));
			}

			plan["column_names"] = std::move(cols);

			jt::Json types;
			types.setArray();

			for(const auto& name : column_names)
			{
				types.getArray().push_back(name.second);
			}

			plan["column_types"] = std::move(types);

			// filters
			jt::Json filters;
			filters.setObject();

			for(const auto& [idx,expr] : column_filters)
			{
				filters[std::to_string(idx)] = expr;
			}

			plan["filters"] = std::move(filters);

			query = plan.toString();
			result = kRocProfVisDmResultSuccess;
		}
	}
	return result;
}

void ComputeQueryFactory::ParseMetricParam(std::string metric_str, uint32_t workload_id, std::set<uint32_t>& metric_ids)
{
	auto metric_lookup_it = m_db->m_metric_uuid_lookup.find(workload_id);
	if (metric_lookup_it == m_db->m_metric_uuid_lookup.end())
	{
		return;
	}

	//x.x.x format
	if (2 == std::count(metric_str.begin(), metric_str.end(), '.'))
	{
		for (const auto& metric : metric_lookup_it->second)
		{

			if (metric.first == metric_str)
			{
				metric_ids.insert(metric.second);
			}
		}
	}
	else
	{
		for (const auto& metric : metric_lookup_it->second)
		{
			if (metric.first.find(metric_str+".") == 0)
			{
				metric_ids.insert(metric.second);
			}
		}
	}
}

    rocprofvis_dm_result_t ComputeQueryFactory::GetComputeMetricValues(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.2.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			std::set<uint32_t> metric_ids;
			std::set<std::string> kernel_ids;
			uint32_t workload_id = 0;
			bool workload_detected = false;
			bool metric_requested = false;
			if (num != 0 && params == nullptr)
			{
				return kRocProfVisDmResultInvalidParameter;
			}
			for (uint32_t i = 0; i < num; i++)
			{
				if (params[i].param_type == kRPVComputeParamKernelId)
				{
					uint64_t kernel_id = 0;
					if (!read_compute_id(params[i].param_str, kernel_id) || kernel_id > UINT32_MAX)
					{
						return kRocProfVisDmResultInvalidParameter;
					}
					auto kernel_it = m_db->m_kernel_workload_lookup.find(
						static_cast<uint32_t>(kernel_id));
					if (kernel_it == m_db->m_kernel_workload_lookup.end()) continue;
					uint32_t w_id = kernel_it->second;
					// accept kernels from single workload only
					if (w_id == workload_id || !workload_detected)
					{
						kernel_ids.insert(std::to_string(kernel_id));
						workload_id = w_id;
						workload_detected = true;
					}
				} else
				if (params[i].param_type == kRPVComputeParamMetricId && workload_detected)
				{
					metric_requested = true;
					ParseMetricParam(params[i].param_str, workload_id, metric_ids);
				}
			}
			if (metric_requested && kernel_ids.size() > 0 && workload_detected)
			{
				query = "SELECT metric_id, metric_name, kernel_uuid, value_name, value from ";
				query += (IsVersionGreaterOrEqual("1.3.0")) ? "compute_kernel_metric_view " : "compute_metric_view ";
				auto metric_lookup_it = m_db->m_metric_uuid_lookup.find(workload_id);
				if (metric_ids.empty() ||
					metric_lookup_it == m_db->m_metric_uuid_lookup.end())
				{
					query += "WHERE 0";
					return kRocProfVisDmResultSuccess;
				}
				query += "WHERE ";
				int count = 0;
				if (metric_ids.size() < metric_lookup_it->second.size())
				{
					query += "metric_uuid IN(";
					for (auto metric_id : metric_ids)
					{
						if (count > 0)
						{
							query += ",";
						}
						query += std::to_string(metric_id);
						count++;
					}
					query += ") AND ";
				}

				count = 0;
				query += "kernel_uuid IN (";
				for (auto kernel_id : kernel_ids)
				{
					if (count > 0)
					{
						query += ",";
					}
					query += kernel_id;
					count++;
				}
				query += ")";
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeQueryFactory::GetComputeMetricValuesByWorkload(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotSupported;
		if (IsVersionGreaterOrEqual("1.3.0"))
		{
			result = kRocProfVisDmResultInvalidParameter;
			std::set<uint32_t> metric_ids;
			std::set<std::string> workload_ids;
			uint32_t workload_id = 0;
			bool workload_detected = false;
			bool metric_requested = false;
			for (uint32_t i = 0; i < num; i++)
			{
				if (params[i].param_type == kRPVComputeParamWorkloadId && !workload_detected)
				{				
					workload_id = std::atol(params[i].param_str);
					workload_detected =
						m_db->m_metric_uuid_lookup.count(workload_id) > 0 ||
						m_db->m_workload_id_set.count(workload_id) > 0;
				} else
					if (params[i].param_type == kRPVComputeParamMetricId && workload_detected)
					{
						metric_requested = true;
						ParseMetricParam(params[i].param_str, workload_id, metric_ids);
					}
			}
			if (metric_requested && workload_detected)
			{
				query = "SELECT metric_id, metric_name, workload_id, workload_name, value_name, value from ";
				query += "compute_workload_metric_view ";
				auto metric_lookup_it = m_db->m_metric_uuid_lookup.find(workload_id);
				if (metric_ids.empty() ||
					metric_lookup_it == m_db->m_metric_uuid_lookup.end())
				{
					query += "WHERE 0";
					return kRocProfVisDmResultSuccess;
				}
				query += "WHERE ";
				int count = 0;
				if (metric_ids.size() < metric_lookup_it->second.size())
				{
					query += "metric_uuid IN(";
					for (auto metric_id : metric_ids)
					{
						if (count > 0)
						{
							query += ",";
						}
						query += std::to_string(metric_id);
						count++;
					}
					query += ") AND ";
				}

				count = 0;
				query += "workload_id = ";
				query += std::to_string(workload_id);
				result = kRocProfVisDmResultSuccess;
			}
		}
		return result;
	}

	rocprofvis_dm_result_t ComputeDatabase::CreateIndexes()
	{ 
		std::vector<std::string> vec;
		uint32_t file_node_id = 0;
		rocprofvis_dm_result_t result = kRocProfVisDmResultNotLoaded;
		std::vector<std::thread> threads;
		auto task = [&](uint32_t db_node_id) {
			result = ExecuteTransaction( vec, db_node_id);
			};

		vec.push_back("CREATE INDEX IF NOT EXISTS idx_dispatch_kernel ON compute_dispatch(kernel_uuid);");
		vec.push_back("CREATE INDEX IF NOT EXISTS idx_dispatch_kernel_duration ON compute_dispatch(kernel_uuid, end_timestamp - start_timestamp);");
		if (m_query_factory.IsVersionGreaterOrEqual("1.3.0"))
		{
			vec.push_back("CREATE INDEX IF NOT EXISTS idx_metric_value_metric_uuid ON compute_workload_metric_value(metric_uuid);");
		}
		else
		{
			vec.push_back("CREATE INDEX IF NOT EXISTS idx_metric_value_metric_uuid ON compute_metric_value(metric_uuid);");
		}
		if (CheckTableExists("compute_pc_sample_state", file_node_id))
		{
			vec.push_back("CREATE INDEX IF NOT EXISTS idx_instruction_line_kernel_symbol ON compute_instruction_line(kernel_symbol_uuid);");
			vec.push_back("CREATE INDEX IF NOT EXISTS idx_kernel_symbol_kernel ON compute_kernel_symbol(kernel_uuid);");
			vec.push_back("CREATE INDEX IF NOT EXISTS idx_kernel_symbol_code_object ON compute_kernel_symbol(code_object_uuid);");
			vec.push_back("CREATE INDEX IF NOT EXISTS idx_pc_sample_state_instruction ON compute_pc_sample_state(instruction_uuid);");
			vec.push_back("CREATE INDEX IF NOT EXISTS idx_pc_sample_stall_reason_state ON compute_pc_sample_stall_reason(pc_sample_state_uuid);");
			if (m_has_pc_source_line_uuid)
			{
				vec.push_back("CREATE INDEX IF NOT EXISTS idx_pc_sample_state_source_line ON compute_pc_sample_state(source_line_uuid);");
			}
		}
		
	    threads.emplace_back(task, file_node_id);      

		for (auto& t : threads)
			t.join();
		return kRocProfVisDmResultSuccess;
	}

	rocprofvis_dm_result_t  ComputeDatabase::ReadTraceMetadata(Future* future)
	{
		ROCPROFVIS_ASSERT_MSG_RETURN(future, ERROR_FUTURE_CANNOT_BE_NULL, kRocProfVisDmResultInvalidParameter);
		DbInstances().push_back({SingleNodeDbInstance(), ""});
		TemporaryDbInstance tmp_db_instance(0);
		while (true)
		{			
			if (kRocProfVisDmResultSuccess != ExecuteSQLQuery(future, &tmp_db_instance, "SELECT * FROM compute_metadata;", &CallbackParseMetadata)) break;
			if (!m_query_factory.SetVersion(m_db_version.c_str()))
			{
				spdlog::error("Unsupported schema version '{}'; the trace cannot be opened.", m_db_version);
				break;
			}
			// Best-effort detection of the optional memory_chart_extdata column so
			// the workload query includes it only when present.
			ExecuteSQLQuery(future, &tmp_db_instance, "SELECT name FROM pragma_table_info('compute_workload') WHERE name = 'memory_chart_layout_extdata';", &CallbackDetectMemoryChartColumn);
            m_has_pc_wave_occupancy_percent = false;
            m_has_pc_active_thread_percent  = false;
            m_has_pc_source_line_uuid       = false;
            ExecuteSQLQuery(
                future, &tmp_db_instance,
                "SELECT name FROM pragma_table_info('compute_pc_sample_state') "
                "WHERE name IN ('wave_occupancy_percent', 'active_thread_percent', "
                "'source_line_uuid');",
                &CallbackDetectPcSampleStateColumns);
            m_has_instruction_type_lookups =
                CheckTableExists("compute_instruction_type_lookup", 0);
            m_has_instruction_sample_tables =
                CheckTableExists("compute_instruction_sample", 0) &&
                CheckTableExists("compute_instruction_sample_lookup", 0);
            m_has_instruction_sample_count = false;
            ExecuteSQLQuery(
                future, &tmp_db_instance,
                "SELECT name FROM pragma_table_info('compute_instruction_sample') "
                "WHERE name = 'count';",
                &CallbackDetectInstructionSampleCountColumn);
            if (kRocProfVisDmResultSuccess != CreateIndexes()) break;
			TraceProperties()->metadata_loaded=true;
			ShowProgress(100-future->Progress(), "Trace metadata successfully loaded", kRPVDbSuccess, future );
			
			std::string store_metrics_lookup_table_query = "SELECT workload_id, metric_uuid, metric_id FROM compute_metric_definition";
			if (kRocProfVisDmResultSuccess != ExecuteSQLQuery(future, &tmp_db_instance, store_metrics_lookup_table_query.c_str(), CallbackStoreMetricsLookupTable)) break;

			std::string store_kernels_lookup_table_query = "SELECT kernel_uuid, workload_id FROM compute_kernel";
			if (kRocProfVisDmResultSuccess != ExecuteSQLQuery(future, &tmp_db_instance, store_kernels_lookup_table_query.c_str(), CallbackGetComputeKernelWorkloadLookupTable)) break;

			// Populate workload IDs directly from compute_workload so that kernel-free
			// workloads are included in the set and return a valid (empty) result instead
			// of InvalidParameter when queried for metrics.
			std::string store_workload_ids_query = "SELECT workload_id FROM compute_workload";
			if (kRocProfVisDmResultSuccess != ExecuteSQLQuery(future, &tmp_db_instance, store_workload_ids_query.c_str(), CallbackStoreWorkloadIdSet)) break;

			return future->SetPromise(kRocProfVisDmResultSuccess);
		}
		
		ShowProgress(0, "Trace metadata not loaded!", kRPVDbError, future );
		return future->SetPromise(future->Interrupted() ? kRocProfVisDmResultDbAbort : kRocProfVisDmResultDbAccessFailed);
	}

	rocprofvis_dm_result_t
		ComputeDatabase::BuildComputeQuery(
			rocprofvis_db_compute_use_case_enum_t use_case, rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
			rocprofvis_dm_string_t& query) {
		rocprofvis_dm_result_t result = kRocProfVisDmResultInvalidParameter;
		switch (use_case)
		{
		case kRPVComputeFetchListOfWorkloads:
			result = m_query_factory.GetComputeListOfWorkloads(num, params, query);
			break;
		case kRPVComputeFetchWorkloadRooflineCeiling:
			result = m_query_factory.GetComputeWorkloadRooflineCeiling(num, params, query);
			break;
		case kRPVComputeFetchWorkloadTopKernels:
			result = m_query_factory.GetComputeWorkloadTopKernels(num, params, query);
			break;
		case kRPVComputeFetchWorkloadKernelsList:
			result = m_query_factory.GetComputeWorkloadKernelsList(num, params, query);
			break;
		case kRPVComputeFetchWorkloadMetricsDefinition:
			result = m_query_factory.GetComputeWorkloadMetricsDefinition(num, params, query);
			break;
		case kRPVComputeFetchKernelRooflineIntensities:
			result = m_query_factory.GetComputeKernelRooflineIntensities(num, params, query);
			break;
		case kRPVComputeFetchKernelMetricCategoriesList: // Unused
			result = m_query_factory.GetComputeKernelMetricCategoriesList(num, params, query);
			break;
		case kRPVComputeFetchMetricCategoryTablesList: // Unused
			result = m_query_factory.GetComputeMetricCategoryTablesList(num, params, query);
			break;
		case kRPVComputeFetchMetricValues:
			result = m_query_factory.GetComputeMetricValues(num, params, query);
			break;
		case kRPVComputeFetchMetricValuesByWorkload:
			result = m_query_factory.GetComputeMetricValuesByWorkload(num, params, query);
			break;
		case kRPVComputeFetchKernelMetricsMatrix:
			result = m_query_factory.GetComputeKernelMetricsMatrix(num, params, query);
			break;
		case kRPVComputeFetchWorkloadMetricValueNames:
			result = m_query_factory.GetComputeWorkloadMetricValueNames(num, params, query);
			break;
		case kRPVComputeFetchKernelSourceFiles:
			result = m_query_factory.GetComputeKernelSourceFiles(num, params, query);
			break;
		case kRPVComputeFetchSourceFileSourceLines:
			result = m_query_factory.GetComputeSourceFileSourceLines(num, params, query);
			break;
		case kRPVComputeFetchKernelCodeObjects:
			result = m_query_factory.GetComputeKernelCodeObjects(num, params, query);
			break;
		case kRPVComputeFetchKernelSymbols:
			result = m_query_factory.GetComputeKernelSymbols(num, params, query);
			break;
		case kRPVComputeFetchKernelInstructionTypeLookups:
			result = m_query_factory.GetComputeKernelInstructionTypeLookups(num, params, query);
			break;
		case kRPVComputeFetchKernelInstructionSamples:
			result = m_query_factory.GetComputeKernelInstructionSamples(num, params, query);
			break;
		case kRPVComputeFetchKernelInstructionSampleLookups:
			result = m_query_factory.GetComputeKernelInstructionSampleLookups(num, params, query);
			break;
		case kRPVComputeFetchMetadata:
			result = m_query_factory.GetComputeMetadata(num, params, query);
			break;
		case kRPVComputeFetchKernelInstructionLines:
			result = m_query_factory.GetComputeKernelInstructionLines(num, params, query);
			break;
		case kRPVComputeFetchKernelInstructionSourceLines:
			result = m_query_factory.GetComputeKernelInstructionSourceLines(num, params, query);
			break;
		case kRPVComputeFetchKernelPcSampleStates:
			result = m_query_factory.GetComputeKernelPcSampleStates(num, params, query);
			break;
		case kRPVComputeFetchKernelPcSampleStallReasons:
			result = m_query_factory.GetComputeKernelPcSampleStallReasons(num, params, query);
			break;
		case kRPVComputeFetchKernelPcSampleStallReasonLookups:
			result = m_query_factory.GetComputeKernelPcSampleStallReasonLookups(num, params, query);
			break;
		case kRPVComputeFetchWorkloadSourceFiles:
			result = m_query_factory.GetComputeWorkloadSourceFiles(num, params, query);
			break;
		case kRPVComputeFetchWorkloadSourceLinePcSampleStates:
			result = m_query_factory.GetComputeWorkloadSourceLinePcSampleStates(num, params, query);
			break;
		case kRPVComputeFetchWorkloadSourceLinePcSampleStallReasons:
			result = m_query_factory.GetComputeWorkloadSourceLinePcSampleStallReasons(num, params, query);
			break;
		case kRPVComputeFetchWorkloadSourceLinePcSampleStallReasonLookups:
			result = m_query_factory.GetComputeWorkloadSourceLinePcSampleStallReasonLookups(num, params, query);
			break;
		default:
			break;
		}
		return result;
	}


	rocprofvis_dm_result_t  ComputeDatabase::ExecuteComputeQueryAsync(
		rocprofvis_db_compute_use_case_enum_t use_case,
		rocprofvis_dm_charptr_t query,
		rocprofvis_db_future_t object,
		rocprofvis_dm_table_id_t* id)
	{
		Future* future = (Future*) object;
		ROCPROFVIS_ASSERT_MSG_RETURN(future, ERROR_FUTURE_CANNOT_BE_NULL, kRocProfVisDmResultInvalidParameter);
		ROCPROFVIS_ASSERT_MSG_RETURN(!future->IsWorking(), ERROR_FUTURE_CANNOT_BE_USED, kRocProfVisDmResultResourceBusy);
		*id = std::hash<std::string>{}(query);
		rocprofvis_dm_result_t   result = BindObject()->FuncCheckTableExists(BindObject()->trace_object, *id);
		if(result != kRocProfVisDmResultNotLoaded)
		{
			return future->SetPromise(result);
		}
		try {
			future->SetWorker(std::move(std::thread([this, use_case, query, future] {
				return ExecuteComputeQuery(use_case, query,future); 
				})));
		}
		catch (std::exception& ex)
		{
			ROCPROFVIS_ASSERT_ALWAYS_MSG_RETURN(ex.what(), kRocProfVisDmResultUnknownError);
		}
		return kRocProfVisDmResultSuccess;
	}


	rocprofvis_dm_result_t  ComputeDatabase::ExecuteComputeQuery(
		rocprofvis_db_compute_use_case_enum_t use_case,
		rocprofvis_dm_charptr_t query,
		Future* future){
		rocprofvis_dm_result_t result = kRocProfVisDmResultSuccess;
		std::string temp_query = query;
		jt::Json kernel_metrics_matrix_plan;
		bool refresh_cached_data = true;
		bool refresh_cached_metrics_data = true;
		ROCPROFVIS_ASSERT_MSG_RETURN(future, ERROR_FUTURE_CANNOT_BE_NULL, kRocProfVisDmResultInvalidParameter);
		while (true)
		{
			ROCPROFVIS_ASSERT_MSG_BREAK(BindObject()->trace_properties, ERROR_TRACE_PROPERTIES_CANNOT_BE_NULL);
			ROCPROFVIS_ASSERT_MSG_BREAK(BindObject()->trace_properties->metadata_loaded, ERROR_METADATA_IS_NOT_LOADED);
			auto it = SupportedUseCases.find(use_case);
			if (it == SupportedUseCases.end())
				break;
			rocprofvis_dm_table_t table = nullptr;
			{
				std::lock_guard lock(m_mutex);
				table = BindObject()->FuncAddTable(BindObject()->trace_object, query, it->second.c_str());
			}
			TemporaryDbInstance tmp_db_instance(0);
			ROCPROFVIS_ASSERT_MSG_RETURN(table, ERROR_TABLE_CANNOT_BE_NULL, kRocProfVisDmResultUnknownError);
			RpvSqliteCallback callback = nullptr;
			switch (use_case)
			{
				case kRPVComputeFetchListOfWorkloads:				
				case kRPVComputeFetchWorkloadKernelsList:
				case kRPVComputeFetchKernelRooflineIntensities:
				case kRPVComputeFetchWorkloadMetricsDefinition:
				case kRPVComputeFetchKernelMetricCategoriesList:
				case kRPVComputeFetchMetricCategoryTablesList:
				case kRPVComputeFetchMetricValues:
				case kRPVComputeFetchMetricValuesByWorkload:
				case kRPVComputeFetchWorkloadMetricValueNames:
				case kRPVComputeFetchKernelSourceFiles:
				case kRPVComputeFetchSourceFileSourceLines:
				case kRPVComputeFetchKernelCodeObjects:
				case kRPVComputeFetchKernelSymbols:
				case kRPVComputeFetchKernelInstructionTypeLookups:
				case kRPVComputeFetchKernelInstructionSamples:
				case kRPVComputeFetchKernelInstructionSampleLookups:
				case kRPVComputeFetchKernelInstructionLines:
				case kRPVComputeFetchKernelInstructionSourceLines:
				case kRPVComputeFetchKernelPcSampleStates:
				case kRPVComputeFetchKernelPcSampleStallReasons:
				case kRPVComputeFetchKernelPcSampleStallReasonLookups:
				case kRPVComputeFetchWorkloadSourceFiles:
				case kRPVComputeFetchWorkloadSourceLinePcSampleStates:
				case kRPVComputeFetchWorkloadSourceLinePcSampleStallReasons:
				case kRPVComputeFetchWorkloadSourceLinePcSampleStallReasonLookups:
				case kRPVComputeFetchMetadata:
					callback = CallbackGetComputeGeneric;
					break;
				case kRPVComputeFetchWorkloadRooflineCeiling:
					callback = CallbackGetComputeRooflineCeiling;
					break;
				case kRPVComputeFetchKernelMetricsMatrix:
				{
					callback = nullptr;
					auto [status, plan] = jt::Json::parse(query);
					if (status != jt::Json::success)
						break;
					kernel_metrics_matrix_plan = plan;
					rocprofvis_db_compute_param_t fetch_kernels_params;
					fetch_kernels_params.param_type = kRPVComputeParamWorkloadId;
					uint32_t workload_id = static_cast<uint32_t>(plan["workload_id"].getLong());
					if (m_last_matrix_workload_id != workload_id)
					{
						std::string workload_id_str = std::to_string(workload_id);
						fetch_kernels_params.param_str = workload_id_str.c_str();
						if (kRocProfVisDmResultSuccess == m_query_factory.GetComputeWorkloadTopKernels(1, &fetch_kernels_params, temp_query) &&
							m_last_top_kernels_query != temp_query)
						{
							m_kernel_stats.clear();
							query = temp_query.c_str();
							callback = CallbackGetComputeWorkloadTopKernels;
							m_last_top_kernels_query = temp_query;
						}
						else
						{
							refresh_cached_data = false;
						}
						m_last_matrix_workload_id = workload_id;
					}
					else
					{
						refresh_cached_data = false;
						refresh_cached_metrics_data = false;
					}
					break;
				}
				case kRPVComputeFetchWorkloadTopKernels:
					if (m_last_top_kernels_query != query)
					{
						m_kernel_stats.clear();
						callback = CallbackGetComputeWorkloadTopKernels;
						m_last_top_kernels_query = query;
					}
					else
					{
						refresh_cached_data = false;
					}
					break;
				default:
					break;
			}

			if (refresh_cached_data)
			{
				if (callback == nullptr)
					break;
				future->ResetRowCount();
				if (kRocProfVisDmResultSuccess != ExecuteSQLQuery(future, &tmp_db_instance, query, table, callback))
					break;
			}
			
			switch (use_case)
			{
			case kRPVComputeFetchWorkloadTopKernels:
				result = ComputeWorkloadTopKernelsMeanAndMedian(table);
				break;
			case kRPVComputeFetchKernelMetricsMatrix:
				if (refresh_cached_metrics_data)
				{
					m_metric_rows.clear();
					future->ResetRowCount();
					if (m_query_factory.IsVersionGreaterOrEqual("1.3.0"))
					{
						temp_query = "SELECT M.kernel_uuid, metric_uuid, LOWER(value_name), value "
							"FROM compute_kernel_metric_value M "
							"JOIN compute_kernel K ON M.kernel_uuid = K.kernel_uuid "
							"WHERE value IS NOT NULL AND K.workload_id = ";
					}
					else
					{
						temp_query = "SELECT M.kernel_uuid, metric_uuid, LOWER(value_name), value "
							"FROM compute_metric_value M "
							"JOIN compute_kernel K ON M.kernel_uuid = K.kernel_uuid "
							"WHERE value IS NOT NULL AND K.workload_id = ";
					}
					temp_query += std::to_string(m_last_matrix_workload_id);
					result = ExecuteSQLQuery(future, &tmp_db_instance, temp_query.c_str(), table, CallbackGetComputeMetricsData);
				}
				else
				{
					result = kRocProfVisDmResultSuccess;
				}
				if (kRocProfVisDmResultSuccess == result)
				{
					result = BuildKernelMetricsMatrix(future, table, kernel_metrics_matrix_plan);
				}
				break;
			}
			if (kRocProfVisDmResultSuccess != result) break;
			ShowProgress(100, it->second.c_str(), kRPVDbSuccess, future);
			return future->SetPromise(kRocProfVisDmResultSuccess);
		}
		ShowProgress(0, "Query could not be executed!", kRPVDbError, future );
		return future->SetPromise(future->Interrupted() ? kRocProfVisDmResultDbAbort : kRocProfVisDmResultDbAccessFailed); 
	}

	int ComputeDatabase::CallbackParseMetadata(void* data, int argc, sqlite3_stmt* stmt,
		char** azColName) {
		ROCPROFVIS_ASSERT_MSG_RETURN(argc==4, ERROR_DATABASE_QUERY_PARAMETERS_MISMATCH, 1);
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		void* func = (void*)&CallbackParseMetadata;
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		db->m_db_version = "0.0.0";
		for (int i = 0; i < argc; i++)
		{
			if (strcmp(azColName[i], "schema_version") == 0)
			{
				db->m_db_version = db->Sqlite3ColumnText(func, stmt, azColName, i);
				break;
			}
		}
		callback_params->future->CountThisRow();
		return 0;
	}

	int ComputeDatabase::CallbackGetComputeKernelWorkloadLookupTable(void* data, int argc, sqlite3_stmt* stmt, char** azColName) {
		(void) argc;
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		void* func = (void*)&CallbackGetComputeKernelWorkloadLookupTable;
		if (callback_params->future->Interrupted()) return 1;
		uint32_t kernel_id = db->Sqlite3ColumnInt(func, stmt, azColName, 0);
		uint32_t workload_id = db->Sqlite3ColumnInt(func, stmt, azColName, 1);
		db->m_kernel_workload_lookup[kernel_id] = workload_id;
		db->m_workload_id_set.insert(workload_id);
		callback_params->future->CountThisRow();
		return 0;
	}

	int ComputeDatabase::CallbackStoreWorkloadIdSet(void* data, int argc, sqlite3_stmt* stmt, char** azColName) {
		(void) argc;
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		void* func = (void*)&CallbackStoreWorkloadIdSet;
		if (callback_params->future->Interrupted()) return 1;
		uint32_t workload_id = db->Sqlite3ColumnInt(func, stmt, azColName, 0);
		db->m_workload_id_set.insert(workload_id);
		callback_params->future->CountThisRow();
		return 0;
	}

	int ComputeDatabase::CallbackDetectMemoryChartColumn(void* data, int /*argc*/, sqlite3_stmt* /*stmt*/, char** /*azColName*/) {
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		// A returned row means the column exists in compute_workload.
		db->m_has_memory_chart_layout_extdata = true;
		callback_params->future->CountThisRow();
		return 0;
	}

    int
    ComputeDatabase::CallbackDetectPcSampleStateColumns(void* data, int /*argc*/,
                                                        sqlite3_stmt* stmt,
                                                        char**        azColName)
    {
        ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
        auto* callback_params =
            static_cast<rocprofvis_db_query_callback_parameters*>(data);
        auto*       db   = static_cast<ComputeDatabase*>(callback_params->db);
        const char* name = db->Sqlite3ColumnText(
            (void*) &CallbackDetectPcSampleStateColumns, stmt, azColName, 0);
        db->m_has_pc_wave_occupancy_percent |=
            strcmp(name, "wave_occupancy_percent") == 0;
        db->m_has_pc_active_thread_percent |= strcmp(name, "active_thread_percent") == 0;
        db->m_has_pc_source_line_uuid |= strcmp(name, "source_line_uuid") == 0;
        callback_params->future->CountThisRow();
        return 0;
    }

    int
    ComputeDatabase::CallbackDetectInstructionSampleCountColumn(
        void* data, int /*argc*/, sqlite3_stmt* /*stmt*/, char** /*azColName*/)
    {
        ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
        auto* callback_params =
            static_cast<rocprofvis_db_query_callback_parameters*>(data);
        auto* db = static_cast<ComputeDatabase*>(callback_params->db);
        db->m_has_instruction_sample_count = true;
        callback_params->future->CountThisRow();
        return 0;
    }

    int ComputeDatabase::CallbackGetComputeGeneric(void *data, int argc, sqlite3_stmt* stmt, char **azColName){
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		void* func = (void*)&CallbackGetComputeGeneric;
		if (callback_params->future->Interrupted()) return 1;
		rocprofvis_dm_table_row_t row =
			db->BindObject()->FuncAddTableRow(callback_params->handle);
		ROCPROFVIS_ASSERT_MSG_RETURN(row, ERROR_TABLE_ROW_CANNOT_BE_NULL, 1);

		if(0 == callback_params->future->GetProcessedRowsCount())
		{
			for (int i=0; i < argc; i++)
			{
				rocprofvis_db_data_type_t type = (rocprofvis_db_data_type_t) sqlite3_column_type(stmt, i);
				auto it = ColumnNameToEnum.find(azColName[i]);
				if (it != ColumnNameToEnum.end())
				{
					if (kRocProfVisDmResultSuccess != db->BindObject()->FuncAddTableColumn(callback_params->handle, azColName[i])) return 1;
					if (kRocProfVisDmResultSuccess != db->BindObject()->FuncAddTableColumnEnum(callback_params->handle,it->second)) return 1;
					if (kRocProfVisDmResultSuccess != db->BindObject()->FuncAddTableColumnType(callback_params->handle,type)) return 1;
				}
			}
		}
		for (int i=0; i < argc; i++)
		{
			auto it = ColumnNameToEnum.find(azColName[i]);
			if (it != ColumnNameToEnum.end())
			{
				std::string column_text = db->Sqlite3ColumnText(func, stmt, azColName, i);
				if (strcmp(azColName[i], "sub_table_id") == 0)
				{
					auto first = column_text.find('.');
					auto second = column_text.find('.', first + 1);
					column_text = column_text.substr(first + 1, second - first - 1);
				}
				else if (strcmp(azColName[i], "entry_id") == 0)
				{
					auto first = column_text.find('.');
					auto second = column_text.find('.', first + 1);
					column_text = (second == std::string::npos) ? "" : column_text.substr(second + 1);
				}
				if (kRocProfVisDmResultSuccess != db->BindObject()->FuncAddTableRowCell(row, column_text.c_str())) return 1;
			}
		}

		callback_params->future->CountThisRow();
		return 0;
	}

	int ComputeDatabase::CallbackGetComputeRooflineCeiling(void *data, int argc, sqlite3_stmt* stmt, char **azColName){
		(void) argc;
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		void* func = (void*)&CallbackGetComputeRooflineCeiling;
		if (callback_params->future->Interrupted()) return 1;
		rocprofvis_dm_table_row_t row =
			db->BindObject()->FuncAddTableRow(callback_params->handle);
		ROCPROFVIS_ASSERT_MSG_RETURN(row, ERROR_TABLE_ROW_CANNOT_BE_NULL, 1);

		std::pair<jt::Json::Status, jt::Json> parsed = jt::Json::parse(db->Sqlite3ColumnText(func, stmt, azColName, 0));
		if (parsed.first == jt::Json::Status::success)
		{
			if(0 == callback_params->future->GetProcessedRowsCount())
			{
				for (auto& [name, enumeration] : RooflineBenchParamToEnum) {
					if (parsed.second.contains(name))
					{
						if (kRocProfVisDmResultSuccess != db->BindObject()->FuncAddTableColumn(callback_params->handle, name.c_str())) return 1;
						if (kRocProfVisDmResultSuccess != db->BindObject()->FuncAddTableColumnEnum(callback_params->handle,enumeration)) return 1;
						if (kRocProfVisDmResultSuccess != db->BindObject()->FuncAddTableColumnType(callback_params->handle,kRPVDataTypeDouble)) return 1;
					}
				}
			}
			for (auto& [name, enumeration] : RooflineBenchParamToEnum) {
				if (parsed.second.contains(name))
				{
					if (kRocProfVisDmResultSuccess != db->BindObject()->FuncAddTableRowCell(row, parsed.second[name].toString().c_str())) return 1;
				}
			}
		}

		callback_params->future->CountThisRow();
		return 0;
	}

    int ComputeDatabase::CallbackGetComputeKernelMetricsMatrix(void* data, int argc,
                                                               sqlite3_stmt* stmt,
                                                               char**        azColName)
    {
        ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
        rocprofvis_db_query_callback_parameters* callback_params =
            (rocprofvis_db_query_callback_parameters*) data;
        ComputeDatabase* db   = (ComputeDatabase*) callback_params->db;
        void*            func = (void*) &CallbackGetComputeKernelMetricsMatrix;
        if(callback_params->future->Interrupted()) return 1;

        rocprofvis_dm_table_row_t row =
            db->BindObject()->FuncAddTableRow(callback_params->handle);
        ROCPROFVIS_ASSERT_MSG_RETURN(row, ERROR_TABLE_ROW_CANNOT_BE_NULL, 1);

        // Add column definitions on first row
        if(0 == callback_params->future->GetProcessedRowsCount())
        {
            for(int i = 0; i < argc; i++)
            {
                rocprofvis_db_data_type_t type =
                    (rocprofvis_db_data_type_t) sqlite3_column_type(stmt, i);

                // Check if this is a known static column
                auto it = ColumnNameToEnum.find(azColName[i]);
                if(it != ColumnNameToEnum.end())
                {
                    // Static column with known enum
                    if(kRocProfVisDmResultSuccess !=
                       db->BindObject()->FuncAddTableColumn(callback_params->handle,
                                                            azColName[i]))
                        return 1;
                    if(kRocProfVisDmResultSuccess !=
                       db->BindObject()->FuncAddTableColumnEnum(callback_params->handle,
                                                                it->second))
                        return 1;
                    if(kRocProfVisDmResultSuccess !=
                       db->BindObject()->FuncAddTableColumnType(callback_params->handle,
                                                                type))
                        return 1;
                }
                else
                {
                    // Dynamic metric column - use generic enum
                    if(kRocProfVisDmResultSuccess !=
                       db->BindObject()->FuncAddTableColumn(callback_params->handle,
                                                            azColName[i]))
                        return 1;
                    if(kRocProfVisDmResultSuccess !=
                       db->BindObject()->FuncAddTableColumnEnum(
                           callback_params->handle, kRPVComputeColumnDynamicMetricValue))
                        return 1;
                    if(kRocProfVisDmResultSuccess !=
                       db->BindObject()->FuncAddTableColumnType(callback_params->handle,
                                                                type))
                        return 1;
                }
            }
        }

        // Add cell values for this row
        for(int i = 0; i < argc; i++)
        {
            std::string column_text = db->Sqlite3ColumnText(func, stmt, azColName, i);
            if(kRocProfVisDmResultSuccess !=
               db->BindObject()->FuncAddTableRowCell(row, column_text.c_str()))
                return 1;
        }

        callback_params->future->CountThisRow();
        return 0;
    }

	int ComputeDatabase::CallbackGetComputeWorkloadTopKernels(void* data, int argc, sqlite3_stmt* stmt, char** azColName) {
		(void) argc;
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		void* func = (void*)&CallbackGetComputeWorkloadTopKernels;
		if (callback_params->future->Interrupted()) return 1;
		uint32_t kernel_uuid = db->Sqlite3ColumnInt(func, stmt, azColName, 0);
		std::string kernel_name = db->Sqlite3ColumnText(func, stmt, azColName, 3);
		uint64_t duration = db->Sqlite3ColumnInt64(func, stmt, azColName, 5);
		bool has_isa_lines = db->Sqlite3ColumnInt(func, stmt, azColName, 6) != 0;
		KernelStats& stats = db->m_kernel_stats[kernel_uuid];
		stats.count++;
		stats.sum += duration;
		stats.min = std::min(stats.min, duration);
		stats.max = std::max(stats.max, duration);
		stats.has_isa_lines = stats.has_isa_lines || has_isa_lines;
		stats.name = kernel_name;
		stats.durations.push_back(duration);

		callback_params->future->CountThisRow();
		return 0;
	}

	int ComputeDatabase::CallbackStoreMetricsLookupTable(void* data, int argc, sqlite3_stmt* stmt, char** azColName) {
		(void) argc;
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		void* func = (void*)&CallbackStoreMetricsLookupTable;
		if (callback_params->future->Interrupted()) return 1;
		MetricRow m;
		uint32_t workload_id = db->Sqlite3ColumnInt(func, stmt, azColName, 0);
		uint32_t metric_uuid = db->Sqlite3ColumnInt(func, stmt, azColName, 1);
		std::string metric_id = db->Sqlite3ColumnText(func, stmt, azColName, 2);
		db->m_metric_id_lookup[workload_id][metric_uuid] = metric_id;
		db->m_metric_uuid_lookup[workload_id].push_back({metric_id, metric_uuid});
		callback_params->future->CountThisRow();
		return 0;
	}

	int ComputeDatabase::CallbackGetComputeMetricsData(void* data, int argc, sqlite3_stmt* stmt, char** azColName) {
		(void) argc;
		ROCPROFVIS_ASSERT_MSG_RETURN(data, ERROR_SQL_QUERY_PARAMETERS_CANNOT_BE_NULL, 1);
		rocprofvis_db_query_callback_parameters* callback_params = (rocprofvis_db_query_callback_parameters*)data;
		ComputeDatabase* db = (ComputeDatabase*)callback_params->db;
		void* func = (void*)&CallbackGetComputeMetricsData;
		if (callback_params->future->Interrupted()) return 1;
		MetricRow m;
		m.kernel_uuid = db->Sqlite3ColumnInt(func, stmt, azColName, 0);
		m.metric_uuid = db->Sqlite3ColumnInt(func, stmt, azColName, 1);
		m.value_name = db->Sqlite3ColumnText(func, stmt, azColName, 2);
		m.value = db->Sqlite3ColumnDouble(func, stmt, azColName, 3);
		db->m_metric_rows.push_back(m);
		callback_params->future->CountThisRow();
		return 0;
	}

	rocprofvis_dm_result_t ComputeDatabase::ComputeWorkloadTopKernelsMeanAndMedian(rocprofvis_dm_table_t table)
	{
		rocprofvis_dm_result_t result = kRocProfVisDmResultInvalidParameter;
		std::pair<std::string, rocprofvis_db_data_type_t> columns[] = { 
			{"kernel_uuid",kRPVDataTypeInt},
			{"kernel_name",kRPVDataTypeString},
			{"dispatch_count",kRPVDataTypeInt},
			{"duration_ns_sum",kRPVDataTypeInt},
			{"duration_ns_mean",kRPVDataTypeDouble},
			{"duration_ns_min",kRPVDataTypeInt},
			{"duration_ns_max",kRPVDataTypeInt},
			{"duration_ns_median",kRPVDataTypeDouble},
			{"has_isa_lines",kRPVDataTypeInt} };

		for (auto& column : columns)
		{
			auto it = ColumnNameToEnum.find(column.first);
			if (it != ColumnNameToEnum.end())
			{
				result = BindObject()->FuncAddTableColumn(table, column.first.c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableColumnEnum(table, it->second);
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableColumnType(table, column.second);
				if (kRocProfVisDmResultSuccess != result) break;
			}
		}
		if (kRocProfVisDmResultSuccess == result)
		{
			for (auto& [kernel, s] : m_kernel_stats) {
				s.mean = static_cast<double>(s.sum) / s.count;

				std::sort(s.durations.begin(), s.durations.end());
				size_t n = s.durations.size();

				if (n % 2 == 0)
					s.median = (s.durations[n / 2 - 1] + s.durations[n / 2]) / 2.0;
				else
					s.median = static_cast<double>(s.durations[n / 2]);
				rocprofvis_dm_table_row_t row = BindObject()->FuncAddTableRow(table);

				result = BindObject()->FuncAddTableRowCell(row, std::to_string(kernel).c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableRowCell(row, s.name.c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableRowCell(row, std::to_string(s.count).c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableRowCell(row, std::to_string(s.sum).c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableRowCell(row, std::to_string(s.mean).c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableRowCell(row, std::to_string(s.min).c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableRowCell(row, std::to_string(s.max).c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableRowCell(row, std::to_string(s.median).c_str());
				if (kRocProfVisDmResultSuccess != result) break;
				result = BindObject()->FuncAddTableRowCell(row, s.has_isa_lines ? "1" : "0");
				if (kRocProfVisDmResultSuccess != result) break;
			}
		}
		return result;
	}

	/**
	 * @brief Build a kernel metrics matrix for a given workload according to a JSON query plan.
	 *
	 * The method interprets the provided JSON @p plan to configure the columns, metric
	 * selectors and optional filters that define the kernel metrics matrix to be
	 * returned. It typically performs the following steps:
	 *  - Extract the workload identifier and requested column names from @p plan.
	 *  - For each requested column, determine the corresponding data type and any
	 *    filter expressions specified in the plan.
	 *  - Construct the set of MetricSelector objects and filter expressions used to
	 *    query the underlying compute database.
	 *  - Populate the destination data model table @p table with the resulting
	 *    kernel metric rows and column metadata.
	 *
	 * @param future Future that receives the message for a filter that could not
	 *               be applied.
	 * @param table  Destination data model table that will be populated with the
	 *               kernel metrics matrix (columns and rows).
	 * @param plan   JSON description of the query plan, including workload_id,
	 *               column descriptions and optional filter specifications.
	 *
	 * @return kRocProfVisDmResultSuccess on success, including when a filter
	 *         cannot be applied: the table then has all its columns and no rows,
	 *         and @p future holds the message. Otherwise an appropriate error code
	 *         if table population fails.
	 */
	rocprofvis_dm_result_t ComputeDatabase::BuildKernelMetricsMatrix(Future* future, rocprofvis_dm_table_t table, jt::Json& plan)
	{
		rocprofvis_dm_result_t result = kRocProfVisDmResultInvalidParameter;
		std::vector<MetricSelector> selectors;

		struct column_data_t
		{
			std::string name;
			rocprofvis_db_data_type_t type;
			bool has_filter;
			FilterExpression filter;
			FilterExpression::Value eval_value;
		};

		std::vector<column_data_t> columns;

		uint32_t workload_id = static_cast<uint32_t>(plan["workload_id"].getLong());

		if (plan.contains("column_names"))
		{
			auto& arr = plan["column_names"].getArray();
			columns.resize(arr.size());
			
			for (int i=0; i < arr.size(); i++)
			{
				columns[i].name = arr[i].getString();
				columns[i].has_filter = false;
			}
		}
		if (plan.contains("column_types"))
		{
			auto& arr = plan["column_types"].getArray();
			for (int i=0; i < arr.size(); i++)
			{
				columns[i].type = (rocprofvis_db_data_type_t)arr[i].getLong();
			}
		}

		// A filter that can't be applied matches no kernels. The columns are still
		// added so the view keeps them, and the future reports the filter.
		std::string filter_error;
		if (plan.contains("filters"))
		{
			auto& obj = plan["filters"].getObject();
			try
			{
				for (auto& s : obj)
				{
					size_t column_index = std::atoll(s.first.c_str());
					columns[column_index].filter = FilterExpression::Parse(columns[column_index].name + " " + s.second.getString());
					columns[column_index].has_filter = true;
				}
			}
			catch (const std::exception& e)
			{
				filter_error = e.what();
			}
		}

		if (plan.contains("metric_selectors"))
		{
			auto& arr = plan["metric_selectors"].getArray();

			for (auto& s : arr)
			{
				MetricSelector sel;
				sel.metric_id = s["metric_id"].getString();
				sel.value_name = s["value_name"].getString();

				selectors.push_back(std::move(sel));

			}
		}

		size_t metric_count = selectors.size();

		std::unordered_map<uint32_t, KernelMetricsRow> matrix;

		for (const auto& [uuid, stats] : m_kernel_stats)
		{
			KernelMetricsRow row;
			row.kernel_uuid = uuid;
			row.stats = stats;
			row.metrics.resize(metric_count, std::numeric_limits<double>::quiet_NaN());

			matrix.emplace(uuid, std::move(row));
		}

		// -----------------------------
		// Pivot metrics
		// -----------------------------
		for (const auto& m : m_metric_rows)
		{
			auto kernel_it = matrix.find(m.kernel_uuid);
			if (kernel_it == matrix.end())
				continue;

			for (size_t i = 0; i < selectors.size(); ++i)
			{
				if (m_metric_id_lookup[workload_id][m.metric_uuid] == selectors[i].metric_id &&
					m.value_name == selectors[i].value_name)
				{
					kernel_it->second.metrics[i] = m.value;
				}
			}
		}

		// -----------------------------
		// Filter
		// -----------------------------
		std::vector<KernelMetricsRow> metrics_rows;
		metrics_rows.reserve(matrix.size());
		for (auto& [uuid, mrow] : matrix)
		{
			if (!filter_error.empty())
			{
				break;
			}

			uint32_t column_index = 0;
			columns[column_index++].eval_value = (double)mrow.kernel_uuid;
			columns[column_index++].eval_value = mrow.stats.name;
			columns[column_index++].eval_value = (double)mrow.stats.sum;
			columns[column_index++].eval_value = (double)mrow.stats.count;

			for (double value : mrow.metrics)
			{
				columns[column_index++].eval_value = value;
			}
			bool passed_evaluation = true;
			try
            {
				
				for (auto column : columns)
				{
					if (column.has_filter)
					{
						if (!column.filter.Evaluate({ {column.name, column.eval_value} }))
						{
							passed_evaluation = false;
							break;
						}
					}
				}			
			}
			catch (const std::exception& e)
			{
				filter_error = e.what();
				break;
			}
			if (passed_evaluation)
			{
				metrics_rows.push_back(std::move(mrow));
			}
		}
		if (!filter_error.empty())
		{
			spdlog::error("Error: {} ", filter_error);
			future->SetErrorMessage("Could not apply filter: " + filter_error);
			metrics_rows.clear();
		}

		int sort_column_index = 0;
		std::string sort_order = "DESC";

		if(plan.contains("sort_column_index"))
			sort_column_index = (int)plan["sort_column_index"].getLong();

		if(plan.contains("sort_order"))
			sort_order = plan["sort_order"].getString();

		bool ascending = (sort_order == "ASC");

		enum column_positions_t
		{
			kRpvColumnId,
			kRpvColumnNames,
			kRpvColumnDurations,
			kRpvColumnInvocations,
			kRpvColumnMetrics
		};

		std::sort(metrics_rows.begin(), metrics_rows.end(), [&](KernelMetricsRow& a, KernelMetricsRow& b) {
			switch (sort_column_index)
			{
			case kRpvColumnNames:
			{
				return ascending ? a.stats.name < b.stats.name : a.stats.name > b.stats.name;
			}
			case kRpvColumnDurations:
			{
				return ascending ? a.stats.sum < b.stats.sum : a.stats.sum > b.stats.sum;
			}
			case kRpvColumnInvocations:
			{
				return ascending ? a.stats.count < b.stats.count : a.stats.count > b.stats.count;
			}
			default:
			{
				uint32_t metrics_column_index = sort_column_index - kRpvColumnMetrics;
				const bool a_missing_metric =
					metrics_column_index >= a.metrics.size() || std::isnan(a.metrics[metrics_column_index]);
				const bool b_missing_metric =
					metrics_column_index >= b.metrics.size() || std::isnan(b.metrics[metrics_column_index]);

				// Keep rows with missing metric values at the end for both sort directions.
				if (a_missing_metric || b_missing_metric)
				{
					if (a_missing_metric != b_missing_metric)
					{
						return !a_missing_metric;
					}
					return a.kernel_uuid < b.kernel_uuid;
				}

				const double a_value = a.metrics[metrics_column_index];
				const double b_value = b.metrics[metrics_column_index];

				if (a_value == b_value)
				{
					return a.kernel_uuid < b.kernel_uuid;
				}

				return ascending ? a_value < b_value : a_value > b_value;
			}
			}
			});

		for (auto& column : columns)
		{
			auto it = ColumnNameToEnum.find(column.name);
			rocprofvis_db_compute_column_enum_t enum_id = kRPVComputeColumnDynamicMetricValue;
			if (it != ColumnNameToEnum.end())
			{
				enum_id = it->second;
			}
			result = BindObject()->FuncAddTableColumn(table, column.name.c_str());
			if (kRocProfVisDmResultSuccess != result) break;
			result = BindObject()->FuncAddTableColumnEnum(table, enum_id);
			if (kRocProfVisDmResultSuccess != result) break;
			result = BindObject()->FuncAddTableColumnType(table, column.type);
			if (kRocProfVisDmResultSuccess != result) break;			
		}

		if (kRocProfVisDmResultSuccess == result)
		{
			for (auto& mrow : metrics_rows)
			{
				rocprofvis_dm_table_row_t row = BindObject()->FuncAddTableRow(table);
				result = BindObject()->FuncAddTableRowCell(row, std::to_string(mrow.kernel_uuid).c_str());
				if (kRocProfVisDmResultSuccess != result) break;

				result = BindObject()->FuncAddTableRowCell(row, mrow.stats.name.c_str());
				if (kRocProfVisDmResultSuccess != result) break;

				result = BindObject()->FuncAddTableRowCell(row, std::to_string(mrow.stats.sum).c_str());
				if (kRocProfVisDmResultSuccess != result) break;

				result = BindObject()->FuncAddTableRowCell(row, std::to_string(mrow.stats.count).c_str());
				if (kRocProfVisDmResultSuccess != result) break;

				for (double value : mrow.metrics)
				{
					std::string str;
					if (!std::isnan(value))
					{
						str = std::to_string(value);
					}
					result = BindObject()->FuncAddTableRowCell(row,  str.c_str());
					if (kRocProfVisDmResultSuccess != result) break;

				}
				if (kRocProfVisDmResultSuccess != result) break;
			}
		}
		return result;
	}

}  // namespace DataModel
}  // namespace RocProfVis
