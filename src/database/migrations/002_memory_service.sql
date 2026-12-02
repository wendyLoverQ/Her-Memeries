-- 模型作业、生涯依据及有来源的自我整理；开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
ALTER TABLE subject ADD COLUMN display_name TEXT;
ALTER TABLE acquisition ADD COLUMN authored_on TEXT;

CREATE TABLE Prompt (
 SourceKey TEXT NOT NULL, Version INTEGER NOT NULL CHECK(Version>0),
 SystemPrompt TEXT NOT NULL, UserPrompt TEXT NOT NULL,
 OutputSchemaJson TEXT NOT NULL CHECK(json_valid(OutputSchemaJson)),
 MaxOutputTokens INTEGER NOT NULL CHECK(MaxOutputTokens>0),
 PRIMARY KEY(SourceKey,Version)
) STRICT;

CREATE TABLE processing_job (
 owner_id TEXT NOT NULL REFERENCES subject(subject_id), job_id TEXT NOT NULL,
 operation_key TEXT NOT NULL, request_sha256 TEXT NOT NULL,
 kind TEXT NOT NULL CHECK(kind IN ('ingest','reflect')),
 status TEXT NOT NULL CHECK(status IN ('queued','running','completed','partial','failed','cancelled')),
 phase TEXT NOT NULL, input_material_id TEXT, source_actor_entity_id TEXT,
 source_author TEXT, authored_on TEXT, prompt_key TEXT, prompt_version INTEGER,
 model_id TEXT, model_hash TEXT, done_count INTEGER NOT NULL DEFAULT 0,
 total_count INTEGER NOT NULL DEFAULT 0, result_json TEXT CHECK(result_json IS NULL OR json_valid(result_json)),
 error_code TEXT, error_detail TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,
 PRIMARY KEY(owner_id,job_id), UNIQUE(owner_id,operation_key),
 FOREIGN KEY(owner_id,input_material_id) REFERENCES material(owner_id,material_id),
 FOREIGN KEY(owner_id,source_actor_entity_id) REFERENCES entity(owner_id,entity_id)
) STRICT;
CREATE INDEX job_queue ON processing_job(status,created_at,job_id);
CREATE INDEX job_owner_page ON processing_job(owner_id,created_at DESC,job_id);

CREATE TABLE biographical_claim (
 owner_id TEXT NOT NULL, claim_id TEXT NOT NULL, entity_id TEXT NOT NULL,
 kind TEXT NOT NULL CHECK(kind IN ('age','birth_date','event_age','reported_stage')),
 age_years INTEGER CHECK(age_years IS NULL OR age_years>=0),
 age_basis TEXT CHECK(age_basis IS NULL OR age_basis IN ('completed_years','unspecified')),
 reference_date TEXT, birth_date TEXT, reported_stage TEXT,
 component_id TEXT NOT NULL, component_revision INTEGER NOT NULL,
 created_seq INTEGER NOT NULL,
 PRIMARY KEY(owner_id,claim_id),
 FOREIGN KEY(owner_id,entity_id) REFERENCES entity(owner_id,entity_id),
 FOREIGN KEY(owner_id,component_id,component_revision) REFERENCES component_revision(owner_id,component_id,component_revision),
 FOREIGN KEY(owner_id,created_seq) REFERENCES change_set(owner_id,change_seq),
 CHECK((kind IN ('age','event_age') AND age_years IS NOT NULL AND age_basis IS NOT NULL AND birth_date IS NULL AND reported_stage IS NULL)
 OR (kind='birth_date' AND birth_date IS NOT NULL AND age_years IS NULL AND reported_stage IS NULL)
 OR (kind='reported_stage' AND reported_stage IN ('childhood','adolescence','adulthood') AND age_years IS NULL AND birth_date IS NULL))
) STRICT;
CREATE INDEX biography_entity ON biographical_claim(owner_id,entity_id,created_seq);

CREATE TABLE personality_revision (
 owner_id TEXT NOT NULL REFERENCES subject(subject_id), revision INTEGER NOT NULL CHECK(revision>0),
 source_snapshot_seq INTEGER NOT NULL, model_id TEXT NOT NULL, model_hash TEXT NOT NULL,
 prompt_key TEXT NOT NULL, prompt_version INTEGER NOT NULL, generated_at INTEGER NOT NULL,
 input_digest TEXT NOT NULL, PRIMARY KEY(owner_id,revision),
 FOREIGN KEY(owner_id,source_snapshot_seq) REFERENCES change_set(owner_id,change_seq),
 FOREIGN KEY(prompt_key,prompt_version) REFERENCES Prompt(SourceKey,Version)
) STRICT;
CREATE TABLE personality_item (
 owner_id TEXT NOT NULL, revision INTEGER NOT NULL, item_id TEXT NOT NULL,
 kind TEXT NOT NULL CHECK(kind IN ('trait','core_memory')),
 title TEXT NOT NULL, statement TEXT NOT NULL,
 status TEXT NOT NULL CHECK(status IN ('supported','hypothesis')),
 PRIMARY KEY(owner_id,revision,item_id),
 FOREIGN KEY(owner_id,revision) REFERENCES personality_revision(owner_id,revision)
) STRICT;
CREATE TABLE personality_evidence (
 owner_id TEXT NOT NULL, revision INTEGER NOT NULL, item_id TEXT NOT NULL,
 component_id TEXT NOT NULL, component_revision INTEGER NOT NULL,
 PRIMARY KEY(owner_id,revision,item_id,component_id,component_revision),
 FOREIGN KEY(owner_id,revision,item_id) REFERENCES personality_item(owner_id,revision,item_id),
 FOREIGN KEY(owner_id,component_id,component_revision) REFERENCES component_revision(owner_id,component_id,component_revision)
) STRICT;
CREATE INDEX personality_source ON personality_evidence(owner_id,component_id,component_revision);

CREATE TRIGGER Prompt_immutable_update BEFORE UPDATE ON Prompt BEGIN SELECT RAISE(ABORT,'prompt_version_immutable'); END;
CREATE TRIGGER Prompt_immutable_delete BEFORE DELETE ON Prompt BEGIN SELECT RAISE(ABORT,'prompt_version_immutable'); END;
CREATE TRIGGER biography_no_update BEFORE UPDATE ON biographical_claim BEGIN SELECT RAISE(ABORT,'biography_immutable'); END;
CREATE TRIGGER biography_no_delete BEFORE DELETE ON biographical_claim BEGIN SELECT RAISE(ABORT,'biography_immutable'); END;
CREATE TRIGGER personality_revision_no_update BEFORE UPDATE ON personality_revision BEGIN SELECT RAISE(ABORT,'personality_version_immutable'); END;
CREATE TRIGGER personality_revision_no_delete BEFORE DELETE ON personality_revision BEGIN SELECT RAISE(ABORT,'personality_version_immutable'); END;
CREATE TRIGGER personality_item_no_update BEFORE UPDATE ON personality_item BEGIN SELECT RAISE(ABORT,'personality_item_immutable'); END;
CREATE TRIGGER personality_item_no_delete BEFORE DELETE ON personality_item BEGIN SELECT RAISE(ABORT,'personality_item_immutable'); END;
CREATE TRIGGER personality_evidence_no_update BEFORE UPDATE ON personality_evidence BEGIN SELECT RAISE(ABORT,'personality_evidence_immutable'); END;
CREATE TRIGGER personality_evidence_no_delete BEFORE DELETE ON personality_evidence BEGIN SELECT RAISE(ABORT,'personality_evidence_immutable'); END;
PRAGMA user_version=2;

CREATE TABLE temporal_projection (
 owner_id TEXT NOT NULL, component_id TEXT NOT NULL, component_revision INTEGER NOT NULL,
 time_surface TEXT, event_earliest TEXT, event_latest TEXT, precision TEXT,
 basis TEXT NOT NULL, acquisition_id TEXT, calculation_version TEXT NOT NULL,
 PRIMARY KEY(owner_id,component_id,component_revision),
 FOREIGN KEY(owner_id,component_id,component_revision) REFERENCES component_revision(owner_id,component_id,component_revision),
 FOREIGN KEY(owner_id,acquisition_id) REFERENCES acquisition(owner_id,acquisition_id),
 CHECK((event_earliest IS NULL)=(event_latest IS NULL)),
 CHECK(event_earliest IS NULL OR (length(event_earliest)=10 AND length(event_latest)=10 AND event_earliest<=event_latest))
) STRICT;
CREATE INDEX temporal_order ON temporal_projection(owner_id,event_earliest,event_latest,component_id);
