// The models every Studio feature shares: one setting, change sets, immutable draft and published revisions,
// preview snapshots, the current entity pointer and append-only events. It knows nothing about websites.
#pragma once

#include <Strata/Model.h>

// One row coordinates every Studio change and holds the schema generation a publication advances.
struct FStudioSetting : Strata::TModel<FStudioSetting>
{
	static constexpr auto _name = "studio.setting";
	static constexpr auto _description = "Studio Setting";
	static constexpr auto _order = "id";

	Strata::FInteger Generation = Integer("generation").String("Generation").Default(0);
	// Incremented under the row lock to serialize Studio mutations; never read by a client.
	Strata::FInteger LockVersion = Integer("lock_version").String("Lock Version").Default(0);
	Strata::FDatetime UpdatedAt = Datetime("updated_at").String("Updated at");
	// One row only: two requests that both find none and both make one leave one, and the other is refused.
	Strata::FChar Singleton = Char("singleton").String("Singleton").Required().Default("one");
	Strata::FConstraint OneRow = Unique("studio_setting_one_row", {"singleton"}, "Studio has one setting row.");
};

// One unit of review and publication, for any Studio-managed entity kind chosen by an app that depends on Studio.
struct FStudioChangeSet : Strata::TModel<FStudioChangeSet>
{
	static constexpr auto _name = "studio.change_set";
	static constexpr auto _description = "Studio Change Set";
	static constexpr auto _order = "id desc";

	Strata::FChar Name = Char("name").Required();
	Strata::FText Summary = Text("summary");
	Strata::FMany2one AuthorId = Many2one("author_id", "res.users").String("Author").Required().Index().OnDelete(Strata::Restrict);
	Strata::FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Required().Index().OnDelete(Strata::Restrict);
	Strata::FSelection State = Selection("state", {{"draft", "Draft"}, {"previewed", "Previewed"}, {"published", "Published"}, {"abandoned", "Abandoned"}})
	                               .String("State")
	                               .Required()
	                               .Default("draft")
	                               .Index();
	Strata::FInteger BaseGeneration = Integer("base_generation").String("Base Generation").Default(0);
	Strata::FChar EntityKind = Char("entity_kind").String("Entity Kind").Required().Index();
	Strata::FChar EntityKey = Char("entity_key").String("Entity Key").Required().Index();
	Strata::FInteger BasePublishedRevisionId = Integer("base_published_revision_id").String("Base Published Revision").Default(0);
	Strata::FInteger CurrentDraftRevisionId = Integer("current_draft_revision_id").String("Current Draft Revision").Default(0);
	Strata::FInteger PreviewRevisionId = Integer("preview_revision_id").String("Preview Revision").Default(0);
	Strata::FInteger PublishedRevisionId = Integer("published_revision_id").String("Published Revision").Default(0);
	Strata::FDatetime CreatedAt = Datetime("created_at").String("Created at");
	Strata::FDatetime ClosedAt = Datetime("closed_at").String("Closed at");

	Strata::FRecordRule CompanyRule =
		Rule("studio_change_set_company_rule", Strata::FLocText("Studio", "RuleChangeSetCompany", "Studio changes of the companies the user works in"), Strata::FDomain{{"company_id", ST_IN, Strata::UserCompanies}}).Global();
};

// One immutable saved draft snapshot.
struct FStudioDraftRevision : Strata::TModel<FStudioDraftRevision>
{
	static constexpr auto _name = "studio.draft_revision";
	static constexpr auto _description = "Studio Draft Revision";
	static constexpr auto _order = "change_set_id, number desc";

	Strata::FMany2one ChangeSetId = Many2one("change_set_id", "studio.change_set").String("Change Set").Required().Index().OnDelete(Strata::Cascade);
	Strata::FInteger Number = Integer("number").String("Number").Required();
	Strata::FText Content = Text("content").String("Content").Required();
	Strata::FChar Digest = Char("digest").String("Digest").Required().Index();
	Strata::FText Validation = Text("validation").String("Validation");
	Strata::FMany2one CreatedBy = Many2one("created_by", "res.users").String("Created by").Required().OnDelete(Strata::Restrict);
	Strata::FDatetime CreatedAt = Datetime("created_at").String("Created at").Required();

	Strata::FConstraint NumberOnce = Unique("studio_draft_revision_number_once", {"change_set_id", "number"}, "This draft revision exists already.");
	Strata::FRecordRule CompanyRule =
		Rule("studio_draft_revision_company_rule", Strata::FLocText("Studio", "RuleDraftCompany", "Draft revisions of Studio changes of the user's companies"),
	         Strata::FDomain{{"change_set_id.company_id", ST_IN, Strata::UserCompanies}})
			.Global();
};

// One immutable preview snapshot of a draft revision.
struct FStudioPreview : Strata::TModel<FStudioPreview>
{
	static constexpr auto _name = "studio.preview";
	static constexpr auto _description = "Studio Preview";
	static constexpr auto _order = "id desc";

	Strata::FMany2one ChangeSetId = Many2one("change_set_id", "studio.change_set").String("Change Set").Required().Index().OnDelete(Strata::Cascade);
	Strata::FMany2one DraftRevisionId = Many2one("draft_revision_id", "studio.draft_revision").String("Draft Revision").Required().Index().OnDelete(Strata::Cascade);
	Strata::FChar Digest = Char("digest").String("Digest").Required();
	Strata::FMany2one CreatedBy = Many2one("created_by", "res.users").String("Created by").Required().OnDelete(Strata::Restrict);
	Strata::FDatetime CreatedAt = Datetime("created_at").String("Created at").Required();
	Strata::FDatetime ExpiresAt = Datetime("expires_at").String("Expires at");
	Strata::FText CompiledContent = Text("compiled_content").String("Compiled").Required();
	Strata::FSelection Status = Selection("status", {{"ready", "Ready"}, {"expired", "Expired"}}).String("Status").Required().Default("ready").Index();

	Strata::FRecordRule CompanyRule =
		Rule("studio_preview_company_rule", Strata::FLocText("Studio", "RulePreviewCompany", "Previews of Studio changes of the user's companies"),
	         Strata::FDomain{{"change_set_id.company_id", ST_IN, Strata::UserCompanies}})
			.Global();
};

// One immutable published revision; history is only ever added to.
struct FStudioPublishedRevision : Strata::TModel<FStudioPublishedRevision>
{
	static constexpr auto _name = "studio.published_revision";
	static constexpr auto _description = "Studio Published Revision";
	static constexpr auto _order = "entity_kind, entity_key, number desc";

	Strata::FChar EntityKind = Char("entity_kind").String("Entity Kind").Required().Index();
	Strata::FChar EntityKey = Char("entity_key").String("Entity Key").Required().Index();
	Strata::FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Required().Index().OnDelete(Strata::Restrict);
	Strata::FInteger Number = Integer("number").String("Number").Required();
	Strata::FInteger ParentRevisionId = Integer("parent_revision_id").String("Parent Revision").Default(0);
	Strata::FInteger OriginDraftRevisionId = Integer("origin_draft_revision_id").String("Origin Draft Revision").Default(0);
	Strata::FMany2one ChangeSetId = Many2one("change_set_id", "studio.change_set").String("Change Set").Required().Index().OnDelete(Strata::Restrict);
	Strata::FInteger SchemaVersion = Integer("schema_version").String("Schema Version").Default(1);
	Strata::FText Content = Text("content").String("Content").Required();
	Strata::FChar Digest = Char("digest").String("Digest").Required();
	Strata::FMany2one PublishedBy = Many2one("published_by", "res.users").String("Published by").Required().OnDelete(Strata::Restrict);
	Strata::FDatetime PublishedAt = Datetime("published_at").String("Published at").Required();
	Strata::FInteger Generation = Integer("generation").String("Generation").Default(0);
	// The one its entity shows now: publishing and rolling back move it, in the same transaction as the entity's pointer.
	Strata::FBoolean IsCurrent = Boolean("is_current").String("Shown now").Default(false).Index();

	Strata::FConstraint NumberOnce = Unique("studio_published_revision_number_once", {"entity_kind", "entity_key", "number"}, "This published revision exists already.");
	Strata::FRecordRule CompanyRule =
		Rule("studio_published_revision_company_rule", Strata::FLocText("Studio", "RulePublishedCompany", "Published Studio revisions of the user's companies"),
	         Strata::FDomain{{"company_id", ST_IN, Strata::UserCompanies}})
			.Global();
	// review: fable: the public reads only what an entity shows now, never the history (a page rolled back stays unseen).
	Strata::FRecordRule PublicRule =
		Rule("studio_published_revision_public_rule", Strata::FLocText("Studio", "RulePublishedPublic", "The public sees only what is shown now"),
	         Strata::FDomain{{"is_current", ST_EQ, true}})
			.OnFor({"base.group_public"});
};

// The current published revision pointer of one Studio-managed entity.
struct FStudioEntity : Strata::TModel<FStudioEntity>
{
	static constexpr auto _name = "studio.entity";
	static constexpr auto _description = "Studio Entity";
	static constexpr auto _order = "entity_kind, entity_key, id";

	Strata::FChar EntityKind = Char("entity_kind").String("Entity Kind").Required().Index();
	Strata::FChar EntityKey = Char("entity_key").String("Entity Key").Required().Index();
	Strata::FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Required().Index().OnDelete(Strata::Restrict);
	Strata::FInteger CurrentPublishedRevisionId = Integer("current_published_revision_id").String("Current Published Revision").Default(0);
	Strata::FInteger SchemaVersion = Integer("schema_version").String("Schema Version").Default(1);
	Strata::FBoolean Active = Boolean("active").Default(true);

	Strata::FConstraint OneEach = Unique("studio_entity_one_each", {"entity_kind", "entity_key"}, "This Studio entity exists already.");
	Strata::FRecordRule CompanyRule =
		Rule("studio_entity_company_rule", Strata::FLocText("Studio", "RuleEntityCompany", "Studio entities of the user's companies"), Strata::FDomain{{"company_id", ST_IN, Strata::UserCompanies}}).Global();
};

// Append-only facts about a change set or entity: saved, previewed, published, rolled back or refused.
struct FStudioEvent : Strata::TModel<FStudioEvent>
{
	static constexpr auto _name = "studio.event";
	static constexpr auto _description = "Studio Event";
	static constexpr auto _order = "id desc";

	Strata::FMany2one ChangeSetId = Many2one("change_set_id", "studio.change_set").String("Change Set").Index().OnDelete(Strata::Restrict);
	Strata::FChar EntityKind = Char("entity_kind").String("Entity Kind").Index();
	Strata::FChar EntityKey = Char("entity_key").String("Entity Key").Index();
	Strata::FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").Required().Index().OnDelete(Strata::Restrict);
	Strata::FMany2one ActorId = Many2one("actor_id", "res.users").String("Actor").Required().OnDelete(Strata::Restrict);
	Strata::FChar Kind = Char("kind").String("Kind").Required();
	Strata::FText Detail = Text("detail").String("Detail");
	Strata::FDatetime At = Datetime("at").String("At").Required();

	Strata::FRecordRule CompanyRule =
		Rule("studio_event_company_rule", Strata::FLocText("Studio", "RuleEventCompany", "Studio events of the user's companies"), Strata::FDomain{{"company_id", ST_IN, Strata::UserCompanies}}).Global();
};
