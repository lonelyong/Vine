#pragma once

#include "appfw_global.hpp"

#include <span>

#include <vine/String.hpp>

#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandDeclaration.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief One "collect this command's input" ask: what to ask, for which command, and about which target.
 *
 * @details
 * - This is the request the one collection seam (`UserIO::readInputAsync()`) carries, and the value a product's input
 *   form is built from. The four facts are one ask, so they travel together: a collector that had to be handed the
 *   command, the title, the sets and the target as four loose parameters could not be extended without changing every
 *   caller, and a form that wanted the document would have to resolve "what is current" for itself (`G4`, `G12`).
 * - `sets` is what to ASK, not the command's whole declaration: the console dispatcher passes only the parameters its
 *   answer still lacks, while the GUI entry passes the whole declaration. An implementation presents what the request
 *   names and leaves the rest absent.
 * - `target` is the dispatch's own target - the document and view the call was resolved against - not "whatever is
 *   current when the form shows". A console entry resolves none and carries an empty target.
 *
 * @warning
 * - The request BORROWS its declaration: the caller keeps `sets` alive until the returned task completes, and a form
 *   copies what it keeps.
 * - Every layer of `target` may be null; a form that depends on one answer null (and the collector falls back to the
 *   generated form) or presents only what needs no target.
 */
struct CommandInputRequest {
    /// Canonical command name; what the input-form table is keyed by and what a title falls back to.
    String command;

    /// The command's description, used as the form's title; a host falls back to a generic caption when empty.
    String title;

    /// What to ask: the command's whole declaration (GUI entry) or the still-missing subset (console dispatcher).
    std::span<const CommandParameterSet> sets;

    /// The document and view the dispatch resolved; every layer may be null (a console entry carries none).
    CommandTarget target;
};

VN_APPFW_NS_END
