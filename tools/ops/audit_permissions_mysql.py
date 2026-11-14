#!/usr/bin/env python3
"""Print reviewed MySQL grants; never connect or apply permissions.
Use fresh role/account identities. Existing broad privileges cannot be narrowed by these grants.
"""
import argparse, re
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--database',required=True);p.add_argument('--writer-role',default='powercomm_audit_writer');p.add_argument('--reader-role',default='powercomm_audit_reader')
p.add_argument('--maintenance-role',help='Opt-in separate local maintenance role; never assign to a runtime account')
a=p.parse_args()
for value in [a.database,a.writer_role,a.reader_role]+([a.maintenance_role] if a.maintenance_role else []):
    if not re.fullmatch(r'[A-Za-z0-9_]{1,64}',value):p.error('Database and role names must use bounded ASCII identifiers.')
if a.maintenance_role in (a.writer_role,a.reader_role):p.error('Maintenance role must be separate from writer and reader roles.')
print('-- Apply with a deployment administrator after inspecting SHOW GRANTS for each assigned account.')
print('-- Runtime accounts must not inherit global/db-wide UPDATE, DELETE, ALTER or DROP privileges on audit storage.')
print(f"CREATE ROLE IF NOT EXISTS '{a.writer_role}';")
print(f"CREATE ROLE IF NOT EXISTS '{a.reader_role}';")
print(f"GRANT SELECT, INSERT ON `{a.database}`.`iam_administration_audit` TO '{a.writer_role}';")
print(f"GRANT SELECT ON `{a.database}`.`iam_administration_audit` TO '{a.reader_role}';")
print('-- Runtime/reader roles deliberately have no UPDATE, DELETE, ALTER, DROP or GRANT OPTION on audit storage.')
print('-- Assign roles only to fresh dedicated accounts; grant business-table rights separately.')
print('-- DBA can still replace rows and recompute digests; retain an independently pinned archive manifest digest.')
if a.maintenance_role:
    print('-- Explicit local maintenance only: verified archives and permanent deduplication receipts are required.')
    print(f"CREATE ROLE IF NOT EXISTS '{a.maintenance_role}';")
    print(f"GRANT SELECT, INSERT, DELETE ON `{a.database}`.`iam_administration_audit` TO '{a.maintenance_role}';")
