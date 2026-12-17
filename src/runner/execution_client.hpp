#pragma once

#include "runner/execute.hpp"
#include "runner/job_pool.hpp"

class ResourceMonitor;

RunResult execute_isolated(const RunSpec& spec, ResourceMonitor& monitor, JobPool::Lane& lane);
