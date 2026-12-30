// Ubuntu's packages chosen with libsolv (see ubuntu_resolver.h)
#include "ubuntu_resolver.h"
#include "from_qos.h"
#include "stanzas.h"

#include "../solv.h"

#include <algorithm>
#include <deque>

namespace pkg::ubuntu::detail {

int flags_of(const std::string_view relation)
{
	if (relation == "<<") {
		return REL_LT;
	}
	if (relation == "<=" || relation == "<") {	// Debian's old "<" means "<="
		return REL_LT | REL_EQ;
	}
	if (relation == ">=" || relation == ">") {
		return REL_GT | REL_EQ;
	}
	return relation == ">>" ? REL_GT : REL_EQ;
}

// One question to libsolv: the installed packages, those of FROM_QOS (as
// installed and locked), and what can be reached from both
class Question {
public:
	Question(const std::span<const std::string> names, const PackageList *list, const InstalledDebs &installed)
		: pool_{pool_create()}, list_{list}, installed_{installed}
	{
		pool_setdisttype(pool_, DISTTYPE_DEB);
		installed_repo_ = repo_create(pool_, "installed");
		available_repo_ = repo_create(pool_, "ubuntu");
		pool_set_installed(pool_, installed_repo_);
		queue_init(&jobs_);
		for (const auto &name : names) {
			reach(name);
		}
		for (const auto &[name, package] : installed) {
			const auto id = add(installed_repo_, name, package.stanza);
			if (!package.is_automatic) {
				queue_push2(&jobs_, SOLVER_USERINSTALLED | SOLVER_SOLVABLE, id);
			}
			reach(name);
			reach_needs(package.stanza);
		}
		add_reached();
		repo_internalize(installed_repo_);
		repo_internalize(available_repo_);
		pool_createwhatprovides(pool_);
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

	void job(const Id how, const std::string_view name) { queue_push2(&jobs_, how | SOLVER_SOLVABLE_NAME, id_of(name)); }
	void job_all(const Id how) { queue_push2(&jobs_, how | SOLVER_SOLVABLE_ALL, 0); }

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

	std::vector<DebStep> steps(const std::set<std::string, std::less<>> &asked) const
	{
		std::vector<DebStep> steps;
		for (int i = 0; i < transaction_->steps.count; ++i) {
			const auto found = stanzas_.find(transaction_->steps.elements[i]);
			if (found == stanzas_.end()) {
				continue;
			}
			DebStep step{.name = std::string{field(found->second, "Package")}, .stanza = std::string{found->second}, .is_automatic = true,
				.replaces = {}};
			const auto old = installed_.find(step.name);
			if (old != installed_.end()) {
				step.replaces = field(old->second.stanza, "Version");
			}
			step.is_automatic = !asked.contains(step.name) && (old == installed_.end() || old->second.is_automatic);
			steps.push_back(std::move(step));
		}
		return steps;
	}

	// The installed packages the transaction removes
	std::vector<std::string> erased() const
	{
		std::vector<std::string> names;
		for (int i = 0; i < transaction_->steps.count; ++i) {
			const Id id = transaction_->steps.elements[i];
			if (transaction_type(transaction_, id, SOLVER_TRANSACTION_SHOW_ACTIVE) == SOLVER_TRANSACTION_ERASE) {
				names.emplace_back(name_of(id));
			}
		}
		return names;
	}

	std::vector<std::string> unneeded() const
	{
		Queue found;
		queue_init(&found);
		solver_get_unneeded(solver_, &found, 0);
		std::vector<std::string> names;
		for (int i = 0; i < found.count; ++i) {
			if (std::string name{name_of(found.elements[i])}; installed_.contains(name)) {
				names.push_back(std::move(name));
			}
		}
		queue_free(&found);
		return names;
	}

private:
	Id id_of(const std::string_view text) { return pool_strn2id(pool_, text.data(), static_cast<unsigned>(text.size()), 1); }
	const char *name_of(const Id id) const { return pool_id2str(pool_, pool_id2solvable(pool_, id)->name); }

	void reach(const std::string_view name)
	{
		if (reached_.insert(std::string{name}).second) {
			to_add_.emplace_back(name);
		}
	}

	void reach_needs(const std::string_view stanza)
	{
		for (const auto &alternatives : needs_of(stanza)) {
			for (const auto &one : alternatives) {
				reach(one.name);
			}
		}
	}

	void add_reached()
	{
		for (; !to_add_.empty(); to_add_.pop_front()) {
			const auto &name = to_add_.front();
			const auto stanza = list_ != nullptr ? list_->find(name) : std::string_view{};
			if (from_qos(name) != nullptr) {
				add_from_qos(name, stanza);
			} else if (!stanza.empty()) {
				stanzas_.emplace(add(available_repo_, name, stanza), stanza);
				reach_needs(stanza);
			} else if (list_ != nullptr) {
				for (const auto &provider : list_->providers_of(name)) {
					reach(provider.name);
				}
			}
		}
	}

	void add_from_qos(const std::string_view name, const std::string_view stanza)
	{
		const Id id = repo_add_solvable(installed_repo_);
		describe(id, name, stanza);
		queue_push2(&jobs_, SOLVER_LOCK | SOLVER_SOLVABLE, id);
		queue_push2(&jobs_, SOLVER_USERINSTALLED | SOLVER_SOLVABLE, id);
	}

	Id add(Repo *repo, const std::string_view name, const std::string_view stanza)
	{
		const Id id = repo_add_solvable(repo);
		describe(id, name, stanza);
		for (const auto &alternatives : needs_of(stanza)) {
			if (alternatives.size() > 1) {	// Debian's preference
				job(SOLVER_FAVOR, alternatives.front().name);
			}
			Id need = 0;
			for (const auto &one : alternatives) {
				const Id dependency = dependency_on(one);
				need = need == 0 ? dependency : pool_rel2id(pool_, need, dependency, REL_OR, 1);
			}
			Solvable *const solvable = pool_id2solvable(pool_, id);
			solvable->solv_requires = repo_addid_dep(repo, solvable->solv_requires, need, 0);
		}
		for (const auto field_name : {"Conflicts", "Breaks"}) {
			for (const auto &alternatives : relations_in(field(stanza, field_name))) {
				Solvable *const solvable = pool_id2solvable(pool_, id);
				solvable->conflicts = repo_addid_dep(repo, solvable->conflicts, dependency_on(alternatives.front()), 0);
			}
		}
		return id;
	}

	// Name, version, and what it provides
	void describe(const Id id, const std::string_view name, const std::string_view stanza)
	{
		Solvable *const solvable = pool_id2solvable(pool_, id);
		solvable->name = id_of(name);
		solvable->evr = id_of(stanza.empty() ? std::string_view{"0"} : field(stanza, "Version"));
		solvable->arch = ARCH_ALL;
		solvable->provides = repo_addid_dep(solvable->repo, solvable->provides,
			pool_rel2id(pool_, solvable->name, solvable->evr, REL_EQ, 1), 0);
		for (const auto &alternatives : relations_in(field(stanza, "Provides"))) {
			solvable->provides = repo_addid_dep(solvable->repo, solvable->provides, dependency_on(alternatives.front()), 0);
		}
	}

	Id dependency_on(const Relation &relation)
	{
		const Id name = id_of(relation.name);
		return relation.relation.empty() ? name : pool_rel2id(pool_, name, id_of(relation.version), flags_of(relation.relation), 1);
	}

	Pool *pool_;
	Repo *installed_repo_ = nullptr;
	Repo *available_repo_ = nullptr;
	const PackageList *list_;	// nullptr: only what is installed counts
	const InstalledDebs &installed_;
	std::set<std::string, std::less<>> reached_;
	std::deque<std::string> to_add_;
	std::map<Id, std::string_view> stanzas_;	// the available packages'
	Queue jobs_;
	Solver *solver_ = nullptr;
	Transaction *transaction_ = nullptr;
};

std::string joined(const std::vector<std::string> &names)
{
	std::string text;
	for (const auto &name : names) {
		text += (text.empty() ? "" : ", ") + name;
	}
	return text;
}

std::expected<std::vector<DebStep>, std::string> answer(Question &question, const std::set<std::string, std::less<>> &asked)
{
	if (const auto solved = question.solve(); !solved) {
		return std::unexpected(solved.error());
	}
	if (const auto erased = question.erased(); !erased.empty()) {
		return std::unexpected("it would remove " + joined(erased));
	}
	return question.steps(asked);
}

std::string why_unknown(const std::string &name, const PackageList &list)
{
	if (const auto *const ours = from_qos(name)) {
		return ours->qos_package.empty() ? name + ": only Ubuntu's install scripts need it, which QOS doesn't run"
			: name + ": comes from QOS's package " + std::string{ours->qos_package};
	}
	std::vector<std::string> providers;
	for (const auto &provider : list.providers_of(name)) {
		providers.emplace_back(provider.name);
	}
	return name + (providers.empty() ? ": no such package (pkg update?)" : ": a name for one of these: " + joined(providers));
}

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

std::expected<std::vector<DebStep>, std::string> plan_install(const std::span<const std::string> names, const PackageList &list,
	const InstalledDebs &installed)
{
	for (const auto &name : names) {
		if (from_qos(name) != nullptr || (!installed.contains(name) && list.find(name).empty())) {
			return std::unexpected(detail::why_unknown(name, list));
		}
	}
	detail::Question question{names, &list, installed};
	for (const auto &name : names) {
		question.job(SOLVER_INSTALL, name);
	}
	return detail::answer(question, {names.begin(), names.end()});
}

std::expected<std::vector<DebStep>, std::string> plan_upgrade(const std::span<const std::string> names, const PackageList &list,
	const InstalledDebs &installed)
{
	if (installed.empty() && names.empty()) {
		return {};
	}
	detail::Question question{names, &list, installed};
	if (names.empty()) {
		question.job_all(SOLVER_UPDATE);
	}
	for (const auto &name : names) {
		if (!installed.contains(name)) {
			return std::unexpected(name + ": not installed");
		}
		question.job(SOLVER_UPDATE, name);
	}
	return detail::answer(question, {});
}

std::vector<std::string> dependents_of(const std::span<const std::string> names, const InstalledDebs &installed)
{
	detail::Question question{{}, nullptr, installed};
	for (const auto &name : names) {
		question.job(SOLVER_ERASE, name);
	}
	if (const auto solved = question.solve(true); !solved) {
		return {solved.error()};
	}
	auto erased = question.erased();
	std::erase_if(erased, [names](const std::string &name) { return std::ranges::contains(names, name); });
	return erased;
}

std::vector<std::string> unneeded(const InstalledDebs &installed)
{
	detail::Question question{{}, nullptr, installed};
	return question.solve() ? question.unneeded() : std::vector<std::string>{};
}

std::set<std::string> needs_from_qos(const std::span<const std::string_view> stanzas)
{
	std::set<std::string> packages;
	for (const auto stanza : stanzas) {
		for (const auto &alternatives : needs_of(stanza)) {
			for (const auto &one : alternatives) {
				if (const auto *const ours = from_qos(one.name); ours != nullptr && !ours->qos_package.empty()) {
					packages.emplace(ours->qos_package);
				}
			}
		}
	}
	return packages;
}

} // namespace pkg::ubuntu
