@{
    # Retail CoreGameCode.pkg: Enum["Levels"] at file offset 0x25AC7.
    # ProfileMgr uses Missions/<level>/DefaultMission; LevelMgr selects the
    # mission key from <level>Registry. See INPUT-02A.2 in R2_PROGRESS.md.
    # These are internal identifiers, not translated display names or armor IDs.
    Levels = @(
        'Escape', 'FirstFlight', 'WeaponCache', 'MaggiaBattle', 'MaggiaCompound',
        'FlyingBase', 'NuclearBase', 'FrozenShip', 'StarkIndustriesBattle',
        'RescueTheScientist', 'GreekMeltdown', 'TinCans', 'IronMonger'
    )
    Mission = 'DefaultMission'
}
