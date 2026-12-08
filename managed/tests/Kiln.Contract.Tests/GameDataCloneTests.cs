// SPDX-License-Identifier: MIT
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.Contract.Tests;

public sealed class GameDataCloneTests
{
    private static readonly Guid SampleGuid = Guid.Parse("6b1e0c52-93a4-4f7e-b2d8-1c5a7e9f3d40");

    [Fact]
    public void ToJson_omits_empty_template_component_and_array_collections()
    {
        var json = new GameDataClone
        {
            Guid = SampleGuid,
            Name = "Bare_Clone",
            Base = "Enemy_Vukah_Melee",
        }.ToJson();

        Assert.Null(json["addComponents"]);
        Assert.Null(json["removeComponents"]);
        Assert.Null(json["copyComponents"]);
        Assert.Null(json["growArrays"]);
    }

    [Fact]
    public void ToJson_serializes_copyComponents_addComponents_removeComponents_and_growArrays()
    {
        var clone = new GameDataClone
        {
            Guid = SampleGuid,
            Name = "Authored_Door_Clone",
            Base = "Prop_Door_Base",
            RemoveComponents = ["SubEntities"],
            AddComponents = ["ColliderResourceComponent", "LogicGraphNodeComponent"],
            CopyComponents =
            {
                ["Destructible"] = "Prop_Door_Large_Iron_02",
                ["Interactable"] = "item:Prop_Door_Large_Iron_02",
            },
            GrowArrays =
            {
                ["ColliderResourceComponent.colliders"] = 1,
                ["ColliderResourceComponent.colliders[0].dataArray"] = new GameDataArrayGrow(2, "BoxColliderData"),
                ["ColliderResourceComponent.colliders[0].joltObjects"] = 1,
                ["ColliderResourceComponent.colliders[0].joltObjects[0].shapeIndexList"] = 2,
            },
            Fields =
            {
                ["LogicGraphNodeComponent.type"] = JsonValue.Create("3c69cf61-bf54-434c-8484-a59e96cf945e"),
            },
        };

        var json = clone.ToJson();

        Assert.Equal(["SubEntities"], json["removeComponents"]!.AsArray().Select(n => (string)n!));
        Assert.Equal(["ColliderResourceComponent", "LogicGraphNodeComponent"], json["addComponents"]!.AsArray().Select(n => (string)n!));
        Assert.Equal("Prop_Door_Large_Iron_02", (string)json["copyComponents"]!["Destructible"]!);
        Assert.Equal("item:Prop_Door_Large_Iron_02", (string)json["copyComponents"]!["Interactable"]!);

        var grow = json["growArrays"]!.AsObject();
        Assert.Equal(
            [
                "ColliderResourceComponent.colliders",
                "ColliderResourceComponent.colliders[0].dataArray",
                "ColliderResourceComponent.colliders[0].joltObjects",
                "ColliderResourceComponent.colliders[0].joltObjects[0].shapeIndexList",
            ],
            grow.Select(kv => kv.Key));
        Assert.Equal(1, (int)grow["ColliderResourceComponent.colliders"]!);
        var variantSpec = grow["ColliderResourceComponent.colliders[0].dataArray"]!.AsObject();
        Assert.Equal(2, (int)variantSpec["count"]!);
        Assert.Equal("BoxColliderData", (string)variantSpec["type"]!);
        Assert.Equal(1, (int)grow["ColliderResourceComponent.colliders[0].joltObjects"]!);
        Assert.Equal(2, (int)grow["ColliderResourceComponent.colliders[0].joltObjects[0].shapeIndexList"]!);
    }
}
