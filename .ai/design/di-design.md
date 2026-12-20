# dependency injection (`di`): container, registration and services

> **Status**: living
> **Last verified**: 2026-12-20
> **Scope**: the `di` module's contract: one container of service registrations keyed by `TypeId`, the registration value, the service lifetime, and how a registration produces an instance.
> It excludes the application-level facade `appfw::ServiceManager` (a thin forwarder to `di::Container`) and the runtime type system itself (`Type`, `Object`).
> **Sources**: `src/fw/di/sdk/vine/di/Container.hpp`, `src/fw/di/sdk/vine/di/Registration.hpp`, `src/fw/di/sdk/vine/di/ServiceBase.hpp`, `src/fw/di/sdk/vine/di/Lifetime.hpp`, `src/fw/di/src/Container.cpp`, `src/fw/di/src/Registration.cpp`, `tests/test_di/test_di.cpp`.
> **Backlog**: none (open items are in `../backlog/`)

## 1. Overview

### 1.1 Problem and background

A framework needs one place to register a service type and hand out instances of it to consumers that must not name the concrete type.
The `di` module is that place: a small Qt-free container over the runtime type system, so a caller asks for a `TypeId` (or a `T`) and receives a shared handle typed as `ServiceBase`.
The contract that must stay true: a resolved instance is always kind of the service type it was requested as, and a registration that cannot satisfy that is rejected where the mistake was declared or reported when it is resolved, instead of producing a wrong-typed object or a stack overflow.

### 1.2 Goals

- One registration per service type, one owner of the singleton cache, and one exit that validates the resolved instance against the resolution target (the impl type when set, otherwise the requested service type).
- Invalid declarations fail at the `Registration` setter that states them; a broken factory result, a null type and a dependency cycle fail at `resolve()`.
- `resolve()` is honest about being a command: it creates and caches instances, so it is not `const`.

### 1.3 Non-goals

- No child or scoped containers, no registration removal, no automatic construction: an instance comes only from a registration's factory, preset instance, or impl chain.
- No thread-safe resolution: the container is single-threaded and the caller owns the thread rule.
- No production consumer yet: nothing outside `tests/test_di` and the `ServiceManager` forwarder registers or resolves a service; new consumers grow the contract only when they exist (`G8`).

### 1.4 One-paragraph conclusion

**`di` is one `Container` holding one `Registration` per service type: a resolution comes from a pre-set instance, an instance factory, or a chained resolution of the impl type's registration; the result must be kind of the resolution target, a factory returning anything else or a cyclic dependency throws, a preset instance is inherently a singleton, and the container is an unsynchronised registry, not an `Object` service.**

## 2. Design Points

### 2.1 A registration is keyed by its service type and answers one path (G1, G4)

- What it is: `Registration::create<T>()` keys the value by `T::desc()`; `Container::add()` accepts one registration per type and throws `ITEM_ALREADY_EXISTS` on a duplicate and `INVALID_ARGUMENTS` when the registration carries no provider at all.
- Why: a service type is the contract consumers ask for, and letting two registrations share one key would make `resolve()` depend on registration order.
- Boundary: the registration is a copyable value; the container copies it into its map and the caller keeps its own value.

### 2.2 Resolution tries one provider in a stated order (G3, G4)

- What it is: a pre-set instance wins; otherwise a factory is called with the resolution target (the impl type when set, otherwise the requested service type); otherwise a chain resolves the impl type's own registration; a provider that answers nothing (a factory returning an empty handle, or a chain reaching no registration) gives an empty handle.
- Why: the resolution target is one name for what the registration is asked to create, so the factory path and the chain path agree; `impl` as the factory's target lets one factory create several implementations, and as a chain it reuses the impl registration without duplicating construction code.
- Boundary: a factory receives `Container&` only to resolve dependencies; the resolution stack and singleton cache belong to the container. The container reads the registration's lifetime, impl and a copy of the factory before calling user code, so a factory may add registrations during resolve without invalidating the state being read.

### 2.3 `impl` is the resolution target, never a service-key alias (G1, G4)

- What it is: `Registration::impl(TypeId)` accepts only a strict subtype of the service type and rejects everything else with `INVALID_ARGUMENTS` (`ARGUMENT_NULL` for null); `resolve()` checks at its single exit that the created object `isKindOf()` the resolution target (`impl` when set, otherwise the requested type) and throws `INVALID_OPERATION` otherwise.
- Why: an unvalidated `impl` gave two answers to one registration, and checking only the service type let a factory contradict a declared `impl`; one target makes `impl` mean the same concrete type whichever provider creates the instance, and one exit check keeps `resolve(TypeId)` and `resolve<T>()` in agreement (`G1`).
- Boundary: the subtype relation is checked at `impl()`, the created instance at the one exit of `resolve()`; `resolve<T>()` shares the handle with a static cast because the exit check already established the kind of `T::desc()`.

### 2.4 Cycles throw and leave the container usable (G11)

- What it is: `Impl::resolving` records the service types whose resolution is in progress; `ResolveScope`'s constructor throws `INVALID_OPERATION` when the type is already on it and otherwise pushes the type, and its destructor pops it so a throwing factory unwinds the stack.
- Why: an unbounded recursive resolve was a stack overflow with no message and no location, and a separate check plus push could drift apart.
- Boundary: the guard covers every creation path (factory and impl chain); a missing impl registration stays an empty handle rather than an exception.

### 2.5 A preset instance is inherently a singleton (G4, G6)

- What it is: `instance(inst)` with a non-empty handle forces `Lifetime::Singleton`; a later `lifetime(Transient)` throws `INVALID_ARGUMENTS`; a lifetime set before `instance()` is overridden; `instance(nullptr)` clears the instance without touching the lifetime.
- Why: a preset instance returns the same object every time, so a Transient lifetime after it was a silently ignored request whose effect depended on call order.
- Boundary: the lifetime getter reports the effective value (`Singleton` whenever an instance is held).

### 2.6 `resolve()` is non-const and the container is a plain registry (G10, G12)

- What it is: `resolve()` mutates the singleton cache and the cycle guard, so it (and `resolve<T>()`, and `ServiceManager::service()`) is a non-const command; it rejects a null type with `ARGUMENT_NULL`; the container no longer derives `ServiceBase` or `Object`, and copying or moving it is deleted.
- Why: a `const` resolve hid a cache write and forced a `const_cast<Container&>` when calling a factory; nothing in the tree resolves a container as a service, so the `Object` base and RTTI were a capability without a consumer (`G8`); one container is one registration set and one cache, so a duplicate would be a second owner (`G1`).
- Boundary: `ServiceBase` remains the common base of services only; `ServiceBased` names the template constraint of `Registration::create<T>()` and `Container::resolve<T>()`.

### 2.7 Not synchronized, one thread at a time (G10)

- What it is: the class note states that registration happens during startup and resolution from the thread that owns the container; `resolve()` mutates unprotected maps and the stack vector.
- Why: claiming thread safety without synchronisation would be a false contract, and adding a lock has no consumer today (`G8`).
- Boundary: services sharing one container across threads synchronise at their own call site or hand out `sptr` handles resolved earlier.

### 2.8 `Registration` answers for its own state (G1, G12)

- What it is: `Registration::hasProvider()` reports whether an instance, a factory or an impl type is set, and `Container::add()` relies on it instead of reading the three fields itself; `instanceFactory()` returns a borrowed `const InstanceFactory&`; a bare `create<T>()` value is refused by `add()` with `INVALID_ARGUMENTS`.
- Why: "what makes a registration usable" is a fact of the registration, so the rule belongs beside its fields and cannot drift from them.
- Boundary: a registration with a provider may still answer empty at resolve time (an unregistered impl chain or an empty factory result); `hasProvider()` says a provider is named, not that an instance always exists.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Registration value | fluent `create<T>()`, `instance()`, `instanceFactory()`, `impl()`, `lifetime()`, `hasProvider()`; validated at the setter | landed |
| F2 | Resolution | preset instance, singleton cache, factory, impl chain; one resolution target | landed |
| F3 | Contract checks | impl subtype check, one exit kind check against the target, cycle detection in `ResolveScope`, null type rejected, preset instance vs lifetime | landed |
| F4 | Lifetime | `Singleton` / `Transient`, fixed `std::uint8_t` underlying type | landed |

### 3.1.1 F1 Registration value

- **Behaviour**: `Registration::create<T>()` starts a registration keyed by `T::desc()` with no provider; `instance()`, `instanceFactory()`, `impl()` and `lifetime()` return `*this` for chaining; `hasProvider()` reports whether any of the three providers is set; `Container::add()` copies the value and refuses a provider-less or duplicate one.
- **Constraints** (C2, C3, C6): the service type is the key; `impl` must be a strict subtype; a pre-set instance must be kind of the service type; a value with `hasProvider() == false` is never added.
- **Requirements** (R1): a declaration that contradicts its own type (`impl`, `instance`, `lifetime`) throws where the setter is called.
- **Acceptance** (T3, T4): `DiTest.ImplMustBeAKindOfTheServiceType`, `DiTest.PresetInstanceRejectsTransientLifetime`, `DiTest.DuplicateRegistrationThrows`, `DiTest.EmptyRegistrationThrows`, `DiTest.RegistrationReportsWhetherItHasAProvider`.

### 3.1.2 F2 Resolution

- **Behaviour**: `resolve(type)` returns the preset instance or cached singleton when present; otherwise it calls the factory with the resolution target, or chains to `resolve(impl)` when no factory is set; a factory may return an empty handle or add registrations during the call; `resolve<T>()` shares the result as `T` with a static cast.
- **Constraints** (C1, C2, C4, C6): the singleton cache is keyed by the requested service type; one registration per type; no synchronisation; a null type is rejected.
- **Requirements** (R2): the returned instance depends only on the registrations and the singleton cache, not on the order of unrelated `resolve()` calls; a provider that answers nothing gives an empty handle.
- **Acceptance** (T1, T2, T6): `DiTest.SingletonFactoryReturnsSameInstance`, `DiTest.TransientFactoryReturnsNewInstance`, `DiTest.ImplTargetPassedToFactory`, `DiTest.ImplChainedResolution`, `DiTest.SingletonImplChainCachesTheChainedInstance`, `DiTest.ImplWithoutFactoryOrRegistrationResolvesNull`, `DiTest.FactoryReturningEmptyResolvesToEmpty`, `DiTest.FactoryMayRegisterAnotherServiceDuringResolve`.

### 3.1.3 F3 Contract checks

- **Behaviour**: an invalid `impl` throws at the setter; a created instance that is not kind of the resolution target throws `INVALID_OPERATION` at the resolve exit; entering a type already being resolved throws `INVALID_OPERATION` from `ResolveScope` and the scope unwinds on every exit; a null type throws `ARGUMENT_NULL`.
- **Constraints** (C1, C3, C6): the resolved instance is kind of the resolution target; `impl` is a strict subtype; a null type is rejected.
- **Requirements** (R1, R3): a broken registration is reported loudly; after a failed resolution the container is usable again.
- **Acceptance** (T3): `DiTest.FactoryReturningAnotherTypeThrows`, `DiTest.FactoryResultMustBeKindOfTheImplType`, `DiTest.CyclicFactoryResolutionThrows`, `DiTest.FailedResolutionUnwindsTheCycleGuard`, `DiTest.NullTypeResolveThrows`.

### 3.1.4 F4 Lifetime

- **Behaviour**: `Lifetime` is `Singleton` or `Transient` with `std::uint8_t` as its underlying type; `lifetime()` stores it; a non-empty preset instance forces `Singleton`; `Transient` after a preset instance throws.
- **Constraints** (C5): a preset instance is always a singleton; the enum's width is part of the public layout.
- **Requirements** (R2): the effective lifetime is observable through `lifetime()`.
- **Acceptance** (T5): `DiTest.PresetInstanceIsSingletonAndValidated`, `DiTest.PresetInstanceRejectsTransientLifetime`.

## 4. Public Interface

### 4.1 `Container`

| Interface | Contract | Notes |
|---|---|---|
| `Container::add` | registers one service descriptor; throws `INVALID_ARGUMENTS` when `hasProvider()` is false and `ITEM_ALREADY_EXISTS` on a duplicate | copies the value |
| `Container::resolve` | resolves a service by `TypeId`; throws `ARGUMENT_NULL` on a null type and `INVALID_OPERATION` on a cycle or a result not kind of the resolution target | non-const; empty handle when unregistered or the provider answers nothing |
| `Container::resolve` (`T`) | resolves then shares the handle as `T` with a static cast | `ServiceBased T` |

### 4.2 `Registration`

| Interface | Contract | Notes |
|---|---|---|
| `Registration::create` | starts a registration keyed by `T::desc()` | `ServiceBased T` |
| `Registration::instance` | preset instance; forces Singleton | validates `isKindOf` |
| `Registration::instanceFactory` | factory callback | replaces any previous factory; getter returns a borrowed `const InstanceFactory&` |
| `Registration::impl` | concrete implementation type, the resolution target | strict subtype, validated at the setter |
| `Registration::lifetime` | instance lifetime | rejects `Transient` with a preset instance |
| `Registration::hasProvider` | whether instance, factory or impl is set | used by `Container::add` |

### 4.3 `ServiceBase` / `Lifetime`

| Interface | Contract | Notes |
|---|---|---|
| `ServiceBase` | `vn::Object` base of every service | carries the runtime type used by `isKindOf` |
| `ServiceBased` | template constraint for a service type | derived from `ServiceBase` |
| `Lifetime` | `Singleton` / `Transient` | `std::uint8_t` underlying type |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- C1: a resolved instance is kind of the resolution target (the impl type when set, otherwise the requested service type), and therefore kind of the service type it was requested as.
- C2: at most one registration exists per service type; registrations are never removed.
- C3: `impl` is a strict subtype of the service type (kind of it, not equal to it).
- C4: the container is not synchronized; `resolve()` mutates the singleton cache and the cycle guard and is non-const.
- C5: a preset instance is always a singleton.
- C6: `Container::add` refuses a registration whose `hasProvider()` is false; `Container::resolve` and `ServiceManager::service` refuse a null type with `ARGUMENT_NULL`.

### 5.2 Requirements (R#)

- R1: a contradicted declaration throws where the setter is called; a broken factory result, a null type or a cycle throws at `resolve()`; an unregistered type, a factory returning an empty handle, or an impl chain that reaches no registration returns an empty handle.
- R2: resolution depends only on the registrations and the singleton cache, never on call order.
- R3: a failed resolution leaves the container usable: the cycle guard is unwound before the exception leaves `resolve()`.

### 5.3 Invariants (N#)

- N1: `Impl::singletons[type]` holds only an instance kind of `type`.
- N2: `Impl::resolving` contains each service type at most once and is empty whenever the outermost `resolve()` returns or throws; only `ResolveScope` pushes to it.
- N3: `Registration::impl()` stores only a strict subtype of the service type.
- N4: a registration with `hasProvider() == false` is never stored in `Impl::regs`.

## 6. Caveats and Traps

### 6.1 A factory that resolves the type being created

- How it fails: a factory calling `resolve<T>()` for its own service type (directly or through another factory) throws `INVALID_OPERATION` with the cycle message.
- How to detect it: the exception comes out of `resolve()`; the cycle stack contains the offending service types in order.
- How to prevent it: pass shared state through the registration that created it, or register the service as a preset instance instead of resolving it from its own factory.

### 6.2 A factory returning a value of another type

- How it fails: `resolve(TypeId)` throws `INVALID_OPERATION` when the factory result is not kind of the resolution target: the impl type when the registration sets one, otherwise the service type.
- How to detect it: the throw happens at the first `resolve()` of that service type.
- How to prevent it: return an object that `isKindOf()` the target type; with `impl` set, a sibling subtype of the service type is still a wrong answer.

### 6.3 Lifetime called after a preset instance

- How it fails: `lifetime(Transient)` throws `INVALID_ARGUMENTS` because a preset instance is inherently a singleton.
- How to detect it: the throw comes from the `Registration` builder, before `add()`.
- How to prevent it: set `lifetime()` before `instance()`, or leave the default; `instance()` reports the effective `Singleton` through `lifetime()`.

### 6.4 Resolving from two threads

- How it fails: concurrent `add()` / `resolve()` races on `Impl::regs`, `Impl::singletons` and `Impl::resolving`, with duplicate singleton construction and possible map or vector corruption.
- How to detect it: a race sanitizer on a test that resolves from two threads, or a duplicate singleton observed.
- How to prevent it: register during startup, resolve on the one thread that owns the container, and share resolved `sptr` handles with other threads.

### 6.5 Chained impl registration that is never registered

- How it fails: a registration with `impl` and no factory returns an empty handle when the impl type has no registration; there is no exception.
- How to detect it: `resolve()` answers empty while the outer registration exists.
- How to prevent it: register the impl type too, or pair `impl` with an instance factory that creates it.

### 6.6 A bare `create<T>()` registration

- How it fails: `Container::add()` throws `INVALID_ARGUMENTS` because the registration has no provider.
- How to detect it: check `hasProvider()` before `add()` when a builder value may finish without a provider.
- How to prevent it: set at least one of `instance()`, `instanceFactory()` or `impl()` before adding.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | `impl` as a service-key alias (no subtype check) | `resolve(TypeId)` and `resolve<T>()` disagreed on the same registration, and a wrong-typed object could be returned (G1, G4) | — |
| D2 | `resolve()` const with a mutable cache | hides a cache write and requires a `const_cast` for the factory; a command that creates instances should not be const (G4, G10) | — |
| D3 | `Container` deriving `ServiceBase` | no consumer resolves a container as a service; the base and RTTI were a capability without a use (G8) | — |
| D4 | Letting a dependency cycle recurse until the stack overflows | the failure has no message, no location and kills the process (G11) | — |
| D5 | Silently ignoring a `lifetime(Transient)` set after a preset instance | the effective lifetime depended on call order, an unwritten convention (G4) | — |
| D6 | `Lifetime` without a fixed underlying type | the enum crosses the public API and is stored in a registration, so its width must not depend on the compiler (G10) | — |
| D7 | Checking a factory result against the requested service type only | let a factory contradict the impl type the registration declares; one resolution target answers both provider paths (G1) | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | singleton / transient / preset instance behaviour | `DiTest.SingletonFactoryReturnsSameInstance`, `DiTest.TransientFactoryReturnsNewInstance`, `DiTest.PresetInstanceIsSingletonAndValidated` |
| T2 | impl as factory target and as impl-registration chain | `DiTest.ImplTargetPassedToFactory`, `DiTest.ImplChainedResolution`, `DiTest.SingletonImplChainCachesTheChainedInstance`, `DiTest.ImplWithoutFactoryOrRegistrationResolvesNull` |
| T3 | contract checks throw and leave the container usable | `DiTest.ImplMustBeAKindOfTheServiceType`, `DiTest.FactoryReturningAnotherTypeThrows`, `DiTest.FactoryResultMustBeKindOfTheImplType`, `DiTest.CyclicFactoryResolutionThrows`, `DiTest.FailedResolutionUnwindsTheCycleGuard`, `DiTest.NullTypeResolveThrows` |
| T4 | duplicate and empty registrations throw; `hasProvider()` reports the provider state | `DiTest.DuplicateRegistrationThrows`, `DiTest.EmptyRegistrationThrows`, `DiTest.RegistrationReportsWhetherItHasAProvider` |
| T5 | preset instance rejects Transient and overrides an earlier lifetime | `DiTest.PresetInstanceRejectsTransientLifetime` |
| T6 | an empty provider answers empty; a factory may add registrations during resolve | `DiTest.FactoryReturningEmptyResolvesToEmpty`, `DiTest.FactoryMayRegisterAnotherServiceDuringResolve` |

## 9. Status and Evolution

### 9.1 Current Status

The contract in this page is implemented in `src/fw/di` and exercised by `tests/test_di`.
No production consumer registers or resolves a service yet; `appfw::ServiceManager` forwards to `di::Container` without adding services of its own.

### 9.2 Known Gaps and Backlog

- No child or scoped containers, no registration removal, no automatic construction: an instance exists only through a registration's factory, preset instance, or impl chain.
- No synchronization: concurrent resolution is outside the contract.
- No production consumers yet; new requirements (scopes, teardown order, service discovery) are added with the first consumer rather than guessed (`G8`).

### 9.3 Compatibility and Migration

- `Container::resolve()` and `ServiceManager::service()` are non-const now.
- `Container` no longer derives `ServiceBase`; the descriptor / `Object` base and `VN_OBJECT_META_*` pair are gone.
- `Registration::impl()` rejects a type that is not a strict subtype of the service type; a registration that used `impl` as an alias to a sibling registration must register the impl (subtype) type instead.
- `Lifetime` now has `std::uint8_t` as its underlying type.
- `Registration::hasProvider()` is added, and `Registration::instanceFactory()` returns a borrowed `const InstanceFactory&` instead of a copy.
- `Container::resolve()` (and `ServiceManager::service()`) rejects a null `TypeId` with `ARGUMENT_NULL`, and a factory result is checked against the resolution target: a registration that sets `impl` now refuses a factory result that is not kind of the impl type.
- The container's class layout changed (no vtable), and the plugin boundary changed with it: the `di::Registration` layout and the `ServiceManager::service()` symbol, so `VN_APPFW_PLUGIN_ABI_VERSION` moved to 44u and every plugin is rebuilt.

## 10. References

### 10.1 Code

- `src/fw/di/sdk/vine/di/Container.hpp` — the container and the template `resolve<T>()`.
- `src/fw/di/sdk/vine/di/Registration.hpp` — the registration value and `InstanceFactory`.
- `src/fw/di/sdk/vine/di/ServiceBase.hpp` — `ServiceBase` and the `ServiceBased` concept.
- `src/fw/di/sdk/vine/di/Lifetime.hpp` — the lifetime enum.
- `src/fw/di/src/Container.cpp` — resolution, singleton cache, cycle guard.
- `src/fw/di/src/Registration.cpp` — setter validation.
- `tests/test_di/test_di.cpp` — the `DiTest` suite.
- `src/fw/appfw/sdk/vine/appfw/ServiceManager.hpp` — the app-facing forwarder.

### 10.2 Documents and ADRs

- `.github/copilot-instructions.md` — the global design constraints `G1`-`G14`.
- `../decisions/ADR-2026-12-19-what-derives-object.md` — the rule that only a type whose runtime type is queried keeps the `Object` base.

### 10.3 External Sources

None.
