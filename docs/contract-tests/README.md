# Contract test vectors

[cases.json](cases.json) gives 16 deterministic scripts from the [testing strategy](../testing.md). They exercise wire messages and observed runtime effects at the same boundaries the independent mocks expose. The table in the testing strategy specifies additional variants for the live Linux tests.

Use one fresh runtime or isolated mock scenario per case. Seed its session, active submission, queue and comparison state from the corresponding Given clause. Deliver inputs in order. Record only the listed boundary's pertinent observable events, in order, under the case ID. Preserve line breaks on wire frames. `.chunk` inputs are raw stream chunks, while symbolic observations such as `history` come from an adapter reading actual service output/state. An adapter must derive observations from the service instead of reading the expected transcript. Cases involving a duplicate may ignore a replay of the same informational acknowledgement. They must record any repeated relay, durable mutation or score.

The observation JSON is an object keyed by case ID with ordered arrays of `{"channel":"…","value":"…"}` events. Mocks may emit known messages and scripted failures. The service under test supplies actual observations for its own boundary. Assign adapter ownership alongside the corresponding service. Full comparison uses:

```text
python docs/contract-tests/verify.py observations.json
```

Pass one or more case IDs after the filename to check a selected boundary. Omit the file and run with `--check-fixtures` for a local schema check. The checker uses only the Python standard library. Current results cover fixture validity and comparison behavior. Tests against actual FIFO services await implementation.
