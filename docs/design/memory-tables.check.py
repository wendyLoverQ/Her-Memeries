#!/usr/bin/env python3
"""检查修订初始 Schema 的结构、写入不变量与必要场景，不操作现有数据库。
开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
"""
import sqlite3
import struct
import sys
from pathlib import Path

sql = Path(__file__).with_name('memory-tables.sql').read_text()
c = sqlite3.connect(':memory:', isolation_level=None)
c.execute('PRAGMA foreign_keys=ON')
results = []


def check(name, condition):
    results.append((name, bool(condition)))


def execute(sql, args=()):
    return c.execute(sql, args)


def sequence(owner, number):
    execute('INSERT INTO change_set(owner_id,change_seq,operation_key,recorded_at) VALUES(?,?,?,?)', (owner, number, f'op-{number}', number))


def seal(owner):
    execute('UPDATE change_set SET is_sealed=1 WHERE owner_id=? AND is_sealed=0', (owner,))


def subject(owner):
    execute('BEGIN')
    execute('INSERT INTO subject VALUES(?,?,?,0)', (owner,owner,owner+'-self'))
    sequence(owner,1)
    execute("INSERT INTO entity(owner_id,entity_id,kind,resolution_state,created_seq) VALUES(?,?,'person','local',1)", (owner,owner+'-self'))
    seal(owner)
    execute('COMMIT')


def component(cid, kind, rev=1, seq=2, memory='m', binding='b'):
    if rev == 1:
        execute('INSERT INTO memory_component VALUES(?,?,?,?,?,?)', ('o',cid,memory,binding,kind,seq))
    execute('INSERT INTO component_revision VALUES(?,?,?,?,NULL)', ('o',cid,rev,seq))


def target(cid, role, ent, ref='t', rev=1):
    execute("INSERT INTO component_target(owner_id,component_id,component_revision,target_id,slot_kind,slot_symbol,target_kind,entity_id) VALUES('o',?,?,?,'role',?,'entity',?)", (cid,rev,ref,role,ent))


def rejected(name, operation, seq=4):
    execute('SAVEPOINT negative')
    try:
        sequence('o',seq)
        try:
            operation()
        except sqlite3.Error:
            check(name,True)
        else:
            check(name,False)
    finally:
        execute('ROLLBACK TO negative')
        execute('RELEASE negative')


try:
    c.executescript(sql)
    check('DDL applies', True)
    tables = execute("SELECT name FROM sqlite_schema WHERE type='table'").fetchall()
    strict = {r[1]:r[5] for r in execute('PRAGMA table_list')}
    check('35 declared tables are STRICT', len(tables)==35 and all(strict[t[0]]==1 for t in tables))
    check('foreign keys enabled', execute('PRAGMA foreign_keys').fetchone()==(1,))
    subject('o');subject('other')
    execute('BEGIN');sequence('other',2)
    execute("INSERT INTO acquisition(owner_id,acquisition_id,created_seq) VALUES('other','other-acq',2)")
    seal('other');execute('COMMIT')
    check('owner self entity is explicit', execute("SELECT count(*) FROM subject s JOIN entity e ON e.owner_id=s.subject_id AND e.entity_id=s.self_entity_id WHERE e.kind='person'").fetchone()==(2,))
    execute('BEGIN')
    execute("INSERT INTO semantic_rule(rule_id,rule_key,version,rule_kind,definition) VALUES('likes','likes',1,'relation','喜欢关系')")
    execute("INSERT INTO semantic_rule_slot(rule_id,slot_symbol,slot_kind,target_type,entity_kind,min_count,max_count) VALUES('likes','subject','role','entity','person',1,1),('likes','object','role','entity','concept',1,1)")
    execute("UPDATE semantic_rule SET is_sealed=1 WHERE rule_id='likes'")
    sequence('o',2)
    execute("INSERT INTO memory VALUES('o','m',2,NULL)")
    execute("INSERT INTO occurrence_binding VALUES('o','m','b','applicability',NULL,2,NULL,NULL)")
    execute("INSERT INTO entity VALUES('o','apple','concept','local',NULL,NULL,2)")
    component('like','relation')
    execute("INSERT INTO component_symbol VALUES('o','like',1,'likes',0,'asserted')")
    target('like','subject','o-self','subject');target('like','object','apple','object')
    raw='我喜欢苹果'.encode()
    execute("INSERT INTO material(owner_id,material_id,sha256,media_type,byte_length,storage_kind,inline_bytes,created_seq) VALUES('o','raw',?,'text/plain',?,'inline',?,2)",('a'*64,len(raw),raw))
    execute("INSERT INTO material_fragment(owner_id,fragment_id,material_id,selector_kind,byte_start,byte_end,created_seq) VALUES('o','fragment','raw','utf8_bytes',0,?,2)",(len(raw),))
    execute("INSERT INTO acquisition(owner_id,acquisition_id,material_id,source_actor_entity_id,created_seq) VALUES('o','acq','raw','o-self',2)")
    execute("INSERT INTO component_evidence(owner_id,component_id,component_revision,evidence_id,evidence_kind,acquisition_id,fragment_id,created_seq) VALUES('o','like',1,'evidence','acquisition','acq','fragment',2)")
    seal('o')
    check('valid relation and source have no violations', execute('SELECT * FROM integrity_violation').fetchall()==[])
    execute('COMMIT')
    execute('BEGIN');sequence('o',3)
    execute("INSERT INTO component_activation VALUES('o','like',1,'use1','test','turn1','use',3,3)")
    seal('o');execute('COMMIT')
    check('use does not create a content revision', execute("SELECT count(*) FROM component_revision WHERE component_id='like'").fetchone()==(1,))
    check('material bytes round trip unchanged', execute("SELECT inline_bytes FROM material WHERE material_id='raw'").fetchone()==(raw,))
    rejected('cross-owner reference refused',lambda:execute("INSERT INTO component_evidence(owner_id,component_id,component_revision,evidence_id,evidence_kind,acquisition_id,created_seq) VALUES('o','like',1,'wrong','acquisition','other-acq',4)"))
    rejected('detail kind mismatch refused',lambda:(component('bad','object',seq=4),execute("INSERT INTO component_symbol VALUES('o','bad',1,'likes',0,'asserted')")))
    rejected('undeclared role refused',lambda:(component('r','relation',seq=4),execute("INSERT INTO component_symbol VALUES('o','r',1,'likes',0,'asserted')"),target('r','unregistered','o-self')))
    rejected('role entity type refused',lambda:(component('r','relation',seq=4),execute("INSERT INTO component_symbol VALUES('o','r',1,'likes',0,'asserted')"),target('r','subject','apple')))
    rejected('role maximum enforced',lambda:(component('r','relation',seq=4),execute("INSERT INTO component_symbol VALUES('o','r',1,'likes',0,'asserted')"),target('r','subject','o-self','a'),target('r','subject','o-self','b')))
    execute('SAVEPOINT missing');sequence('o',4);component('incomplete','relation',seq=4);execute("INSERT INTO component_symbol VALUES('o','incomplete',1,'likes',0,'asserted')");seal('o')
    check('unfilled required slots listed', execute("SELECT count(*) FROM integrity_violation WHERE rule='slot_min_count'").fetchone()==(2,))
    execute('ROLLBACK TO missing');execute('RELEASE missing')
    rejected('mixed target payload refused',lambda:(component('st','state',seq=4),execute("INSERT INTO component_target(owner_id,component_id,component_revision,target_id,slot_kind,target_kind,entity_id,value_text) VALUES('o','st',1,'x','target','entity','o-self','bad')")))
    rejected('inline material length enforced',lambda:execute("INSERT INTO material(owner_id,material_id,sha256,media_type,byte_length,storage_kind,inline_bytes,created_seq) VALUES('o','bad',?,'text/plain',10,'inline',?,4)",('b'*64,b'1')))
    rejected('fragment must be within material',lambda:execute("INSERT INTO material_fragment(owner_id,fragment_id,material_id,selector_kind,byte_start,byte_end,created_seq) VALUES('o','bad','raw','utf8_bytes',0,999,4)"))
    rejected('repeated use event refused',lambda:execute("INSERT INTO component_activation VALUES('o','like',1,'use2','test','turn1','use',4,4)"))
    rejected('content rewrite refused',lambda:execute("UPDATE component_symbol SET negated=1 WHERE component_id='like'"))
    try:
        target('like','subject','o-self','late')
    except sqlite3.Error:
        check('sealed content rejects late child insert', True)
    else:check('sealed content rejects late child insert',False)
    rejected('immutable evidence deletion refused',lambda:execute("DELETE FROM component_evidence WHERE evidence_id='evidence'"))
    rejected('new revision requires prior closure',lambda:execute("INSERT INTO component_revision VALUES('o','like',2,4,NULL)"))
    execute('SAVEPOINT revision');sequence('o',4)
    execute("UPDATE component_revision SET valid_to_seq=4 WHERE component_id='like'")
    component('like','relation',rev=2,seq=4)
    execute("INSERT INTO component_symbol VALUES('o','like',2,'likes',1,'asserted')")
    target('like','subject','o-self','subject',2);target('like','object','apple','object',2);seal('o')
    current=execute("SELECT s.negated FROM component_symbol s JOIN component_revision r USING(owner_id,component_id,component_revision) WHERE r.component_id='like' AND r.valid_to_seq IS NULL").fetchall()
    old=execute("SELECT s.negated FROM component_symbol s JOIN component_revision r USING(owner_id,component_id,component_revision) WHERE r.component_id='like' AND r.valid_from_seq<=2 AND (r.valid_to_seq IS NULL OR r.valid_to_seq>2)").fetchall()
    check('old and current snapshots are independently readable', old==[(0,)] and current==[(1,)] and execute('SELECT * FROM integrity_violation').fetchall()==[])
    execute('ROLLBACK TO revision');execute('RELEASE revision')
    rejected('change sequence gap refused',lambda:sequence('o',6))
    rejected('report requires actual value',lambda:execute("INSERT INTO component_state_report(owner_id,component_id,component_revision,report_id,state_kind,reported_at,created_seq) VALUES('o','like',1,'r','confidence',4,4)"))
    rejected('nonfinite computed value refused',lambda:execute("INSERT INTO component_state_revision(owner_id,component_id,component_revision,state_id,calculation_version,state_version,acquisition_id,value_num,evaluated_at,created_seq) VALUES('o','like',1,'s','fixture-only',1,'acq',1e999,4,4)"))
    rejected('state chain cannot skip its first version',lambda:execute("INSERT INTO component_state_revision(owner_id,component_id,component_revision,state_id,calculation_version,state_version,acquisition_id,value_num,evaluated_at,created_seq) VALUES('o','like',1,'s','fixture-only',2,'acq',0.5,4,4)"))
    rejected('nested alternatives refused',lambda:(execute("INSERT INTO occurrence_binding VALUES('o','m','alternative','applicability','b',4,NULL,NULL)"),execute("INSERT INTO occurrence_binding VALUES('o','m','nested','applicability','alternative',4,NULL,NULL)")))
    execute("INSERT INTO embedding_space VALUES('space','local','fixture','fixture',NULL,'text',2,'float32_le','mean','L2','cosine')")
    execute("INSERT INTO embedding_profile VALUES('profile','space','fixture',1,'fixture','','',1,0,512,'fixture','fixture')")
    rejected('embedding dimensional byte length enforced',lambda:execute("INSERT INTO component_embedding(owner_id,component_id,component_revision,embedding_id,profile_id,source_snapshot_seq,input_material_id,dependency_digest,vector_bytes,created_seq) VALUES('o','like',1,'e','profile',2,'raw','digest',?,4)",(struct.pack('<f',1),)))
    rejected('embedding NaN refused',lambda:execute("INSERT INTO component_embedding(owner_id,component_id,component_revision,embedding_id,profile_id,source_snapshot_seq,input_material_id,dependency_digest,vector_bytes,created_seq) VALUES('o','like',1,'e','profile',2,'raw','digest',?,4)",(struct.pack('<ff',float('nan'),1),)))
    for migration in sorted((Path(__file__).resolve().parents[2]/'src/database/migrations').glob('*.sql')):
        c.executescript(migration.read_text())
    if execute('PRAGMA user_version').fetchone() != (8,):
        raise RuntimeError('current schema version mismatch')
    if execute("SELECT count(*) FROM pragma_table_list WHERE schema='main' AND name NOT LIKE 'sqlite_%' AND type='table' AND strict=1").fetchone() != (42,):
        raise RuntimeError('current STRICT table count mismatch')
    if execute('SELECT count(*) FROM Prompt').fetchone() != (9,):
        raise RuntimeError('validated prompts missing')
    check('foreign_key_check empty',execute('PRAGMA foreign_key_check').fetchall()==[])
    check('integrity and precommit view clean',execute('PRAGMA integrity_check').fetchone()==('ok',) and execute('SELECT * FROM integrity_violation').fetchall()==[])
except Exception as e:
    print('CHECK_EXECUTION_FAILED',type(e).__name__,str(e));sys.exit(1)
finally:
    c.close()
for name,passed in results: print(('PASS ' if passed else 'FAIL ')+name)
print(f'{sum(ok for _,ok in results)}/{len(results)} checks passed; sqlite {sqlite3.sqlite_version}')
sys.exit(0 if len(results)==31 and all(ok for _,ok in results) else 1)
