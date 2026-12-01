#include "repository/ApnsRepository.h"
#include "common/Logger.h"
#include "databases/ConnectionLease.h"
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <stdexcept>
#include <string>

ApnsRepository::ApnsRepository(DatabasePool& pool) : pool_(pool) {}

void ApnsRepository::createInstallation(const boost::uuids::uuid& installation_id,
    const std::array<unsigned char, 32>& secret_hash) {
    backend::logging::Scope operationLog{"ApnsRepository", "createInstallation"};
    constexpr char hex[] = "0123456789abcdef";
    std::string digest_hex(secret_hash.size() * 2, '0');
    for (std::size_t i = 0; i < secret_hash.size(); ++i) {
        digest_hex[2 * i] = hex[secret_hash[i] >> 4];
        digest_hex[2 * i + 1] = hex[secret_hash[i] & 15];
    }
    const std::string parameters[] = {boost::uuids::to_string(installation_id), digest_hex};
    ConnectionLease lease{pool_};
    auto result = lease.connection().execute(R"(
        INSERT INTO app.installations
            (installation_id, secret_hash, state, revision, created_at, last_seen_at)
        VALUES ($1::uuid, decode($2::text, 'hex'), 'active', 0,
                clock_timestamp(), clock_timestamp())
        RETURNING installation_id
    )", parameters);
    if (result.rowCount() != 1 ||
        boost::uuids::string_generator{}(std::string{result.value(0, 0)}) != installation_id) {
        throw std::runtime_error("Installation insert result is invalid");
    }
}
