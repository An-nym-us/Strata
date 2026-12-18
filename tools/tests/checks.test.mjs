// The tools' own unit tests for the source checks: every read method of IStore, angle-bracket and
// relative includes between parts, and the forms of hand-written memory the memory check must catch.
import assert from 'node:assert/strict'
import test from 'node:test'

import { read } from '../lib.mjs'
import { includeProblems, included } from '../parts.mjs'
import { handWrittenMemory, storeMethodProblems, storeMethods, storeReadMethods, STORE_OTHER_METHODS, STORE_READ_METHODS, unmarkedReads } from '../rules.mjs'

test('the access check catches every IStore read, LoadApps included, and lets marked or non-read calls through', () => {
  const text = 'void F()\n{\n\tauto Apps = Env->Store().LoadApps();\n}'
  assert.equal(unmarkedReads('probe', text).length, 1)
  for (const method of STORE_READ_METHODS) {
    const call = `void F()\n{\n\tauto Rows = Env->Store().${method}(Table, Ids, Columns);\n}`
    assert.equal(unmarkedReads('probe', call).length, 1, method)
    assert.equal(unmarkedReads('probe', call.replace('\tauto', '\t// access: none, a probe\n\tauto')).length, 0, method)
  }
  assert.equal(unmarkedReads('probe', 'void F()\n{\n\tauto Rows = Database->Connections.Schema().LoadApps();\n}').length, 1)
  assert.equal(unmarkedReads('probe', 'void F()\n{\n\tauto Rows = Env->LiveSchema().LoadApps();\n}').length, 1)
  assert.equal(unmarkedReads('probe', 'void F()\n{\n\tEnv->Store().SaveApps(Apps);\n}').length, 0)
})

test('every IStore virtual is classified as reading or not, so a new one cannot slip past the check', () => {
  const listed = [...STORE_READ_METHODS, ...STORE_OTHER_METHODS]
  const header = ['struct IStore', '{', '\t\tvirtual ~IStore() = default;', ...listed.map((name) => `\t\tvirtual void ${name}();`), '\t\tvirtual void NewVirtual();', '};'].join('\n')
  assert.deepEqual(storeMethods(header), [...listed, 'NewVirtual'])
  assert.deepEqual(storeReadMethods(header), STORE_READ_METHODS)
  assert.deepEqual(storeMethodProblems(header), [
    'src/storage/Store.h: IStore::NewVirtual is new: put it in STORE_READ_METHODS or STORE_OTHER_METHODS in tools/rules.mjs',
  ])
  assert.ok(storeMethodProblems(header.replace('\t\tvirtual void SaveApps();\n', '')).some((problem) => problem.includes('IStore::SaveApps')))
  assert.deepEqual(storeMethodProblems(read('src/storage/Store.h')), [])
})

test('the parts check reads angle-bracket and relative includes that point at a later part', () => {
  const text = ['#include <server/Server.h>', '#include "../server/Remote.h"'].join('\n')
  assert.deepEqual(included('src/records/Example.cpp', text), [
    { header: 'server/Server.h', part: 'server' },
    { header: 'server/Remote.h', part: 'server' },
  ])
  const problems = includeProblems('src/records/Example.cpp', text, new Set())
  assert.equal(problems.length, 2)
  assert.match(problems[0], /Example\.cpp includes server\/Server\.h, but records comes before server/)
  assert.match(problems[1], /Example\.cpp includes server\/Remote\.h, but records comes before server/)
})

test('the parts check still lets the SDK, earlier parts and known exceptions through', () => {
  const allowed = ['#include <Strata/Sdk.h>', '#include <storage/Store.h>', '#include "records/Own.h"'].join('\n')
  assert.deepEqual(included('src/records/Example.cpp', allowed), [
    { header: 'storage/Store.h', part: 'storage' },
    { header: 'records/Own.h', part: 'records' },
  ])
  assert.deepEqual(included('src/records/Example.cpp', '#include "./Own.h"'), [{ header: 'records/Own.h', part: 'records' }])
  assert.deepEqual(included('apps/base/models/Example.h', '#include "../models/Other.h"'), [{ header: 'base/models/Other.h', part: 'base' }])
  const seen = new Set()
  assert.deepEqual(includeProblems('src/records/Example.cpp', allowed, seen), [])
  assert.deepEqual(includeProblems('src/basics/Example.cpp', '#include <Strata/Sdk.h>\n', new Set()), [])
  assert.deepEqual(includeProblems('src/records/Example.cpp', '#include "access/Access.h"\n', seen), [])
  assert.ok(seen.has('records -> access/Access.h'))
})

test('the memory check catches default-initialised, array, nothrow and placement new', () => {
  const byHand = [
    'auto* P = new Thing;',
    'auto* P = new int;',
    'auto* P = new Thing[4];',
    'auto* P = new (std::nothrow) Thing;',
    'auto* P = new (Buffer) Thing(1);',
    'auto* P = new Thing(1);',
    'auto* P = new Thing{1};',
    'auto* P = ::new Thing;',
    'delete P;',
    'delete[] P;',
    'auto* P = malloc(1);',
  ]
  for (const line of byHand) {
    assert.equal(handWrittenMemory('probe', line).length, 1, line)
  }
  assert.match(handWrittenMemory('probe', '// one\nauto* P = new Thing;')[0], /^probe:2 /)
})

test('the memory check still lets strings, comments, smart pointers and = delete through', () => {
  const allowed = [
    '// new Thing;',
    'auto Text = "new Thing;";',
    'auto Other = std::make_unique<Thing>();',
    'auto Renewed = renew(Thing);',
    'auto Raw = R"(new Thing;)";',
    'void* operator new (std::size_t Size) noexcept;',
    'void F() = delete;',
    '/*\na new Thing;\n*/\nauto* P = new (std::nothrow) Thing;',
  ]
  for (const line of allowed.slice(0, -1)) {
    assert.deepEqual(handWrittenMemory('probe', line), [], line)
  }
  assert.deepEqual(handWrittenMemory('probe', allowed[allowed.length - 1]).map((problem) => problem.replace(/^probe:\d+ /, '')), [
    'holds memory by hand: use a smart pointer or a container, or name the file in tools/lists/own-memory.txt with why',
  ])
})
