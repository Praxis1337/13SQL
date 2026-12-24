#include "executor/portal.hpp"

namespace portal
{

	Portal::Portal() : state_(PortalState::READY), plan_(nullptr) {}

	void Portal::Start(unique_ptr<planner::AbstractPlanNode> plan)
	{
		plan_  = std::move(plan);
		state_ = PortalState::READY;
	}

	// for mouad to pass the Plan here for the executor
	bool Portal::Run(executar::Executor& executor, executar::QueryResult& result)
	{
		if (!plan_)
			throw runtime_error("Portal::Run: no plan set. Call Start() first.");

		result = executor.Execute(plan_.get());
		state_ = PortalState::RUNNING;

		// for the MVP, Run() always completes the full query
		// future: return true if more rows are available
		Close();
		return false;
	}

	void Portal::Close()
	{
		plan_.reset();
		state_ = PortalState::DONE;
	}

}
