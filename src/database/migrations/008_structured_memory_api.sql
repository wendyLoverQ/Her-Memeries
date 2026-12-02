-- 结构化写入与本地向量索引；开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
CREATE TABLE processing_job_next (
 owner_id TEXT NOT NULL REFERENCES subject(subject_id), job_id TEXT NOT NULL,
 operation_key TEXT NOT NULL, request_sha256 TEXT NOT NULL,
 kind TEXT NOT NULL CHECK(kind IN ('ingest','reflect','embedding')),
 status TEXT NOT NULL CHECK(status IN ('queued','running','completed','partial','failed','cancelled')),
 phase TEXT NOT NULL, input_material_id TEXT, source_actor_entity_id TEXT,
 source_author TEXT, authored_on TEXT, prompt_key TEXT, prompt_version INTEGER,
 target_memory_id TEXT,
 model_id TEXT, model_hash TEXT, done_count INTEGER NOT NULL DEFAULT 0,
 total_count INTEGER NOT NULL DEFAULT 0, result_json TEXT CHECK(result_json IS NULL OR json_valid(result_json)),
 error_code TEXT, error_detail TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,
 CHECK(kind<>'embedding' OR target_memory_id IS NOT NULL),
 FOREIGN KEY(owner_id,target_memory_id) REFERENCES memory(owner_id,memory_id),
 PRIMARY KEY(owner_id,job_id), UNIQUE(owner_id,operation_key),
 FOREIGN KEY(owner_id,input_material_id) REFERENCES material(owner_id,material_id),
 FOREIGN KEY(owner_id,source_actor_entity_id) REFERENCES entity(owner_id,entity_id)
) STRICT;
INSERT INTO processing_job_next(owner_id,job_id,operation_key,request_sha256,kind,status,phase,input_material_id,source_actor_entity_id,source_author,authored_on,prompt_key,prompt_version,model_id,model_hash,done_count,total_count,result_json,error_code,error_detail,created_at,updated_at) SELECT owner_id,job_id,operation_key,request_sha256,kind,status,phase,input_material_id,source_actor_entity_id,source_author,authored_on,prompt_key,prompt_version,model_id,model_hash,done_count,total_count,result_json,error_code,error_detail,created_at,updated_at FROM processing_job;
DROP TABLE processing_job;
ALTER TABLE processing_job_next RENAME TO processing_job;
CREATE INDEX job_queue ON processing_job(status,created_at,job_id);
CREATE INDEX job_owner_page ON processing_job(owner_id,created_at DESC,job_id);
UPDATE processing_job SET status='cancelled',phase='cancelled',error_code='operation_removed',
 error_detail='Automatic text extraction and personality generation are no longer provided by the memory service.'
 WHERE kind IN ('ingest','reflect') AND status IN ('queued','running');
PRAGMA user_version=8;
