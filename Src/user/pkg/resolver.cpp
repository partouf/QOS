// Choosing packages and versions with libsolv (see resolver.h)
#include "resolver.h"

#include "solv.h"

#include <algorithm>
#include <map>
#include <set>

namespace pkg::detail {

// The name libsolv gives a need or a provided library, without its
// version: "so:libz.so", "module:fs", "export:_ZN...", or a package's own
// name
std::string dependency_name(const Need &need)
{
	return need.kind == NeedKind::PACKAGE ? need.name : to_text(Need{.kind = need.kind, .name = need.name});
}

// One question to libsolv: a pool with the installed packages (and the
// running system as one more installed, locked package that provides the
// modules, exports and libraries it has), the catalogue's versions that
// aren't withdrawn, and a solver
class Question {
public:
	Question(const Catalogue &catalogue, const InstalledSet &installed, const SystemView &system)
		: pool_{pool_create()}, installed_{installed}
	{
		pool_setarch(pool_, "noarch");
		installed_repo_ = repo_create(pool_, "@installed");
		available_repo_ = repo_create(pool_, "bindist");
		pool_set_installed(pool_, installed_repo_);
		for (const auto &[name, package] : installed) {
			const auto id = add(installed_repo_, name, package.version, package.provides, package.needs);
			installed_ids_.emplace(name, id);
		}
		for (const auto &[name, candidates] : catalogue) {
			for (const auto &candidate : candidates) {
				if (!candidate.is_withdrawn) {
					const auto &manifest = candidate.manifest;
					manifests_.emplace(add(available_repo_, name, manifest.version, manifest.provides, manifest.needs), &manifest);
				}
			}
		}
		add_system(catalogue, installed, system);
		repo_internalize(installed_repo_);
		repo_internalize(available_repo_);
		pool_createwhatprovides(pool_);
		queue_init(&jobs_);
		queue_push2(&jobs_, SOLVER_LOCK | SOLVER_SOLVABLE, system_id_);
		queue_push2(&jobs_, SOLVER_USERINSTALLED | SOLVER_SOLVABLE, system_id_);
		for (const auto &[name, package] : installed) {
			if (package.reason == Reason::EXPLICIT) {
				queue_push2(&jobs_, SOLVER_USERINSTALLED | SOLVER_SOLVABLE, installed_ids_.at(name));
			}
		}
	}

	~Question()
	{
		if (transaction_ != nullptr) {
			transaction_free(transaction_);
		}
		if (solver_ != nullptr) {
			solver_free(solver_);
		}
		queue_free(&jobs_);
		pool_free(pool_);
	}

	Question(const Question &) = delete;
	Question &operator=(const Question &) = delete;

	void job(const Id how, const std::string_view name)
	{
		queue_push2(&jobs_, how | SOLVER_SOLVABLE_NAME, pool_strn2id(pool_, name.data(), static_cast<unsigned>(name.size()), 1));
	}

	void job_all(const Id how) { queue_push2(&jobs_, how | SOLVER_SOLVABLE_ALL, 0); }

	// Solved, its transaction in installation order; why not otherwise.
	// may_uninstall: installed packages may be removed to meet the jobs
	std::expected<void, std::string> solve(const bool may_uninstall = false)
	{
		solver_ = solver_create(pool_);
		solver_set_flag(solver_, SOLVER_FLAG_ALLOW_UNINSTALL, may_uninstall ? 1 : 0);
		if (solver_solve(solver_, &jobs_) != 0) {
			std::string why;
			const auto count = solver_problem_count(solver_);
			for (Id problem = 1; problem <= static_cast<Id>(count); ++problem) {
				why += (why.empty() ? "" : "; ") + std::string{solver_problem2str(solver_, problem)};
			}
			return std::unexpected(why);
		}
		transaction_ = solver_create_transaction(solver_);
		transaction_order(transaction_, 0);
		return {};
	}

	// The steps of the transaction: what to install (dependencies first);
	// erased lists the installed packages it would remove
	Plan plan(const std::set<std::string, std::less<>> &asked, std::vector<std::string> &erased) const
	{
		Plan plan;
		for (int i = 0; i < transaction_->steps.count; ++i) {
			const Id id = transaction_->steps.elements[i];
			const Solvable *solvable = pool_id2solvable(pool_, id);
			const std::string name{pool_id2str(pool_, solvable->name)};
			if (solvable->repo == installed_repo_) {
				const auto type = transaction_type(transaction_, id, SOLVER_TRANSACTION_SHOW_ACTIVE);
				if (type == SOLVER_TRANSACTION_ERASE) {
					erased.push_back(name);
				}
				continue;
			}
			const auto manifest = manifests_.find(id);
			if (manifest == manifests_.end()) {
				continue;
			}
			const auto old = installed_.find(name);
			const bool is_installed = old != installed_.end();
			const auto reason = asked.contains(name) || (is_installed && old->second.reason == Reason::EXPLICIT)
				? Reason::EXPLICIT : Reason::DEPENDENCY;
			plan.steps.push_back({.manifest = *manifest->second, .reason = reason,
				.replaces = is_installed ? std::optional{old->second.version} : std::nullopt});
		}
		return plan;
	}

	// The installed packages nothing explicitly installed needs
	std::vector<std::string> unneeded() const
	{
		Queue found;
		queue_init(&found);
		solver_get_unneeded(solver_, &found, 0);
		std::vector<std::string> names;
		for (int i = 0; i < found.count; ++i) {
			if (found.elements[i] != system_id_) {
				names.emplace_back(pool_id2str(pool_, pool_id2solvable(pool_, found.elements[i])->name));
			}
		}
		queue_free(&found);
		return names;
	}

private:
	Id add(Repo *repo, const std::string_view name, const std::string_view version, const std::vector<Need> &provides,
		const std::vector<Need> &needs)
	{
		const Id id = repo_add_solvable(repo);
		Solvable *solvable = pool_id2solvable(pool_, id);
		solvable->name = pool_strn2id(pool_, name.data(), static_cast<unsigned>(name.size()), 1);
		solvable->evr = pool_strn2id(pool_, version.data(), static_cast<unsigned>(version.size()), 1);
		solvable->arch = ARCH_NOARCH;
		solvable->provides = repo_addid_dep(repo, solvable->provides,
			pool_rel2id(pool_, solvable->name, solvable->evr, REL_EQ, 1), 0);
		for (const auto &provided : provides) {
			solvable->provides = repo_addid_dep(repo, solvable->provides, dependency(provided, REL_EQ), 0);
		}
		for (const auto &need : needs) {
			solvable->solv_requires = repo_addid_dep(repo, solvable->solv_requires, dependency(need, REL_GT | REL_EQ), 0);
		}
		return id;
	}

	// A need or a provided library for libsolv: its name, with relation and
	// version if it has a version
	Id dependency(const Need &need, const int relation)
	{
		const Id name = pool_str2id(pool_, dependency_name(need).c_str(), 1);
		if (need.version.empty()) {
			return name;
		}
		return pool_rel2id(pool_, name, pool_str2id(pool_, need.version.c_str(), 1), relation, 1);
	}

	// The running system as a package: what it has of what any package needs.
	// Its libraries have no version: libsolv takes a provide without one as
	// every version, so a need of a system library with at_least is met by
	// any
	void add_system(const Catalogue &catalogue, const InstalledSet &installed, const SystemView &system)
	{
		std::set<std::string> provided;
		const auto consider = [&](const Need &need) {
			const bool has = (need.kind == NeedKind::MODULE && system.has_module(need.name))
				|| (need.kind == NeedKind::EXPORT && system.has_export(need.name))
				|| (need.kind == NeedKind::LIBRARY && system.has_library(need.name));
			if (has) {
				provided.insert(dependency_name(need));
			}
		};
		for (const auto &[name, candidates] : catalogue) {
			for (const auto &candidate : candidates) {
				std::ranges::for_each(candidate.manifest.needs, consider);
			}
		}
		for (const auto &[name, package] : installed) {
			std::ranges::for_each(package.needs, consider);
		}
		system_id_ = repo_add_solvable(installed_repo_);
		Solvable *solvable = pool_id2solvable(pool_, system_id_);
		solvable->name = pool_str2id(pool_, "(the running QOS)", 1);
		solvable->evr = pool_str2id(pool_, "1", 1);
		solvable->arch = ARCH_NOARCH;
		for (const auto &dependency : provided) {
			solvable->provides = repo_addid_dep(installed_repo_, solvable->provides, pool_str2id(pool_, dependency.c_str(), 1), 0);
		}
	}

	Pool *pool_;
	Repo *installed_repo_ = nullptr;
	Repo *available_repo_ = nullptr;
	Id system_id_ = 0;
	Queue jobs_;
	Solver *solver_ = nullptr;
	Transaction *transaction_ = nullptr;
	const InstalledSet &installed_;
	std::map<std::string, Id, std::less<>> installed_ids_;
	std::map<Id, const Manifest *> manifests_;
};

std::string joined(const std::vector<std::string> &names)
{
	std::string text;
	for (const auto &name : names) {
		text += (text.empty() ? "" : ", ") + name;
	}
	return text;
}

const Candidate *version_in(const std::vector<Candidate> &candidates, const std::string_view version)
{
	const auto found = std::ranges::find_if(candidates,
		[version](const Candidate &candidate) { return candidate.manifest.version == version; });
	return found == candidates.end() ? nullptr : &*found;
}

} // namespace pkg::detail

namespace pkg {

std::expected<Plan, std::string> plan_install(const std::span<const std::string> names, const Catalogue &catalogue,
	const InstalledSet &installed, const SystemView &system)
{
	detail::Question question{catalogue, installed, system};
	std::set<std::string, std::less<>> asked;
	for (const auto &name : names) {
		if (!installed.contains(name) && !catalogue.contains(name)) {
			return std::unexpected(name + ": no such package (pkg update?)");
		}
		question.job(SOLVER_INSTALL, name);
		asked.insert(name);
	}
	if (const auto solved = question.solve(); !solved) {
		return std::unexpected(solved.error());
	}
	std::vector<std::string> erased;
	auto plan = question.plan(asked, erased);
	if (!erased.empty()) {
		return std::unexpected("it would remove " + detail::joined(erased));
	}
	return plan;
}

std::expected<Plan, std::string> plan_reinstall(const std::span<const std::string> names, const Catalogue &catalogue,
	const InstalledSet &installed)
{
	Plan plan;
	std::set<std::string, std::less<>> planned;
	for (const auto &name : names) {
		const auto here = installed.find(name);
		if (here == installed.end()) {
			return std::unexpected(name + ": not installed");
		}
		if (!planned.insert(name).second) {
			continue;
		}
		const auto &version = here->second.version;
		const auto known = catalogue.find(name);
		const auto *const candidate = known == catalogue.end() ? nullptr : detail::version_in(known->second, version);
		if (candidate == nullptr) {
			return std::unexpected(name + " " + version + ": not in the cache (pkg update, or pkg upgrade " + name + ")");
		}
		plan.steps.push_back({.manifest = candidate->manifest, .reason = here->second.reason, .replaces = {}});
	}
	return plan;
}

std::expected<Plan, std::string> plan_upgrade(const std::span<const std::string> names, const Catalogue &catalogue,
	const InstalledSet &installed, const SystemView &system)
{
	detail::Question question{catalogue, installed, system};
	if (names.empty()) {
		question.job_all(SOLVER_UPDATE);
	}
	for (const auto &name : names) {
		if (!installed.contains(name)) {
			return std::unexpected(name + ": not installed");
		}
		question.job(SOLVER_UPDATE, name);
	}
	if (const auto solved = question.solve(); !solved) {
		return std::unexpected(solved.error());
	}
	std::vector<std::string> erased;
	auto plan = question.plan({}, erased);
	if (!erased.empty()) {
		return std::unexpected("it would remove " + detail::joined(erased));
	}
	return plan;
}

std::vector<std::string> dependents_of(const std::string_view name, const InstalledSet &installed, const SystemView &system)
{
	detail::Question question{{}, installed, system};
	question.job(SOLVER_ERASE, name);
	if (!question.solve(true)) {
		return {std::string{name} + " (libsolv refused: see pkg info)"};
	}
	std::vector<std::string> erased;
	static_cast<void>(question.plan({}, erased));
	std::erase(erased, std::string{name});
	return erased;
}

std::vector<std::string> unneeded(const InstalledSet &installed, const SystemView &system)
{
	detail::Question question{{}, installed, system};
	if (!question.solve()) {
		return {};
	}
	return question.unneeded();
}

} // namespace pkg
