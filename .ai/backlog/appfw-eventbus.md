# appfw EventBus backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T1 | O(N²) drain on a large pending set | `DeliveryRegistry::remove` scans the pending vector, so draining N parked deliveries - one per `deliverPostedCalls()` round - costs O(N²) | the event loop stalls with tens of thousands of Main deliveries parked at once, or a profile shows the drain dominating a shutdown | `../design/appfw-eventbus.md` §9.2 |
